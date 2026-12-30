/* INDI Server for protocol version 1.7.
 * Copyright (C) 2007 Elwood C. Downey <ecdowney@clearskyinstitute.com>
                 2013 Jasem Mutlaq <mutlaqja@ikarustech.com>
                 2022 Ludovic Pollet
    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/
#include "RemoteDvrInfo.hpp"
#include "Utils.hpp"
#include "Constants.hpp"
#include "Msg.hpp"
#include "CommandLineArgs.hpp"

#include <cerrno>
#include <cstdio>
#include <sys/socket.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <system_error>
#include <thread>
#include <netinet/in.h>
#include <netdb.h>

using namespace indiserver::constants;

void RemoteDvrInfo::extractRemoteId(const std::string &name, std::string &o_host, int &o_port, std::string &o_dev) const
{
    char dev[MAXINDIDEVICE] = {0};
    char host[maxStringBufferLength] = {0};

    /* extract host and port from name*/
    int indi_port = indiPortDefault;
    if (sscanf(name.c_str(), "%[^@]@%[^:]:%d", dev, host, &indi_port) < 2)
    {
        // Device missing? Try a different syntax for all devices
        if (sscanf(name.c_str(), "@%[^:]:%d", host, &indi_port) < 1)
        {
            log(fmt("Bad remote device syntax: %s\n", name.c_str()));
            Bye();
        }
    }

    o_host = host;
    o_port = indi_port;
    o_dev = dev;
}

/* start the given remote INDI driver connection.
 * The server keeps running while the connection is made: messages for this driver are queued and sent once it is
 * established. An attempt that fails or takes longer than connectTimeoutSeconds is repeated after retryDelaySeconds,
 * as often as the maximum number of restarts (-r) allows. After that this driver is terminated.
 */
void RemoteDvrInfo::start()
{
    std::string dev;
    extractRemoteId(name, host, port, dev);

    connectTimer.set<RemoteDvrInfo, &RemoteDvrInfo::onConnectTimeout>(this);
    retryTimer.set<RemoteDvrInfo, &RemoteDvrInfo::onRetry>(this);

    /* create the socket first, so that messages can be queued for it */
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0)
    {
        log(fmt("socket(%s,%d): %s\n", host.c_str(), port, strerror(errno)));
        failLater(0);
        return;
    }
    fcntl(sockfd, F_SETFL, fcntl(sockfd, F_GETFL, 0) | O_NONBLOCK);

    holdIo(true);
    this->setFds(sockfd, sockfd);

    connectError = ETIMEDOUT;
    connectTimer.start(connectTimeoutSeconds);

    /* N.B. storing name now is key to limiting outbound traffic to this
     * dev.
     */
    if (!dev.empty())
        this->dev.insert(dev);

    /* Sending getProperties with device lets remote server limit its
     * outbound (and our inbound) traffic on this socket to this device.
     */
    XMLEle *root = addXMLEle(NULL, "getProperties");

    if (!dev.empty())
    {
        addXMLAtt(root, "device", dev.c_str());
        addXMLAtt(root, "version", TO_STRING(INDIV));
    }
    else
    {
        // This informs downstream server that it is connecting to an upstream server
        // and not a regular client. The difference is in how it treats snooping properties
        // among properties.
        addXMLAtt(root, "device", "*");
        addXMLAtt(root, "version", TO_STRING(INDIV));
    }

    Msg *mp = new Msg(nullptr, root);

    /* an address needs no resolver */
    struct in_addr address;
    if (inet_pton(AF_INET, host.c_str(), &address) == 1)
        connectTo(address);
    else
        resolveHost();

    // pushmsg can kill this. do at end
    pushMsg(mp);
}

namespace
{
struct Resolved
{
    int error;
    struct in_addr address;
};
}

void RemoteDvrInfo::resolveHost()
{
    int fds[2];
    if (pipe(fds) < 0)
    {
        log(fmt("pipe: %s\n", strerror(errno)));
        failLater(0);
        return;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);

    const std::string name = host;
    const int out = fds[1];
    try
    {
        /* The thread shares nothing with this object, which may be gone when the answer arrives. Writing to the
         * closed pipe then fails, SIGPIPE being ignored.
         */
        std::thread([name, out]()
        {
            Resolved result{};
            struct addrinfo hints, *list = nullptr;
            memset(&hints, 0, sizeof(hints));
            hints.ai_family   = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            result.error = getaddrinfo(name.c_str(), nullptr, &hints, &list);
            if (result.error == 0)
            {
                result.address = reinterpret_cast<struct sockaddr_in *>(list->ai_addr)->sin_addr;
                freeaddrinfo(list);
            }
            /* smaller than PIPE_BUF: written as a whole or not at all */
            if (write(out, &result, sizeof(result)) < 0) {}
            ::close(out);
        }).detach();
    }
    catch (const std::system_error &e)
    {
        log(fmt("resolver thread: %s\n", e.what()));
        ::close(fds[0]);
        ::close(fds[1]);
        failLater(0);
        return;
    }

    resolverFd = fds[0];
    resolving.set<RemoteDvrInfo, &RemoteDvrInfo::onResolved>(this);
    resolving.start(resolverFd, ev::READ);
}

void RemoteDvrInfo::onResolved(ev::io &, int)
{
    Resolved result{};
    bool complete = read(resolverFd, &result, sizeof(result)) == sizeof(result);
    closeResolver();

    if (!complete || result.error)
    {
        log(fmt("getaddrinfo(%s): %s\n", host.c_str(), complete ? gai_strerror(result.error) : "no answer"));
        connectionFailed(0);
        return;
    }
    connectTo(result.address);
}

void RemoteDvrInfo::closeResolver()
{
    if (resolverFd == -1)
        return;
    resolving.stop();
    ::close(resolverFd);
    resolverFd = -1;
}

void RemoteDvrInfo::connectTo(const struct in_addr &address)
{
    struct sockaddr_in serv_addr;
    (void)memset((char *)&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr   = address;
    serv_addr.sin_port   = htons(port);

    if (connect(getWFd(), (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0 && errno != EINPROGRESS)
    {
        failLater(errno);
        return;
    }

    connecting.set<RemoteDvrInfo, &RemoteDvrInfo::onConnected>(this);
    connecting.start(getWFd(), ev::WRITE);
}

void RemoteDvrInfo::onConnected(ev::io &, int)
{
    int error = 0;
    socklen_t length = sizeof(error);
    if (getsockopt(getWFd(), SOL_SOCKET, SO_ERROR, &error, &length) < 0)
        error = errno;
    if (error)
    {
        connectionFailed(error);
        return;
    }

    connecting.stop();
    connectTimer.stop();
    if (userConfigurableArguments->verbosity > 0)
        log(fmt("socket=%d\n", getWFd()));
    holdIo(false);
}

void RemoteDvrInfo::failLater(int error)
{
    connectError = error;
    connectTimer.stop();
    connectTimer.start(0);
}

void RemoteDvrInfo::onConnectTimeout(ev::timer &, int)
{
    connectionFailed(connectError);
}

void RemoteDvrInfo::connectionFailed(int error)
{
    /* error is 0 when the reason has already been logged */
    if (error)
        log(fmt("connect(%s,%d): %s\n", host.c_str(), port, strerror(error)));

    connecting.stop();
    connectTimer.stop();
    closeResolver();
    setFds(-1, -1);
    clearMsgQueue();

    /* Nothing was ever received over this connection, so there is nothing to tell the clients about */
    dev.clear();

    if (restart && restarts < userConfigurableArguments->maxRestartAttempts)
    {
        log(fmt("trying again in %.0f s\n", retryDelaySeconds));
        retryTimer.start(retryDelaySeconds);
        return;
    }
    close();
}

void RemoteDvrInfo::onRetry(ev::timer &, int)
{
    /* count the restart and start a new attempt, like for any terminated driver */
    close();
}

RemoteDvrInfo::RemoteDvrInfo(): DvrInfo(false)
{}

RemoteDvrInfo::RemoteDvrInfo(const RemoteDvrInfo &model):
    DvrInfo(model),
    host(model.host),
    port(model.port)
{}

RemoteDvrInfo::~RemoteDvrInfo()
{
    closeResolver();
}

RemoteDvrInfo * RemoteDvrInfo::clone() const
{
    return new RemoteDvrInfo(*this);
}