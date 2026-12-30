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
#pragma once

#include "DvrInfo.hpp"

#include <string>
#include <ev++.h>

class RemoteDvrInfo: public DvrInfo
{
        /* One attempt to reach the remote server:
         *   start() -> resolve the host name -> connectTo() -> onConnected()
         * Nothing in it blocks. While it lasts, messages for this driver are queued (holdIo).
         */

        /* Resolve the host name in a thread, because getaddrinfo() can block for many seconds.
         * The thread writes its result to a pipe that the event loop watches.
         */
        void resolveHost();
        void onResolved(ev::io &, int);
        void closeResolver();
        ev::io resolving;
        int resolverFd = -1;

        /* begin to connect, without waiting for the answer */
        void connectTo(const struct in_addr &address);

        /* The connection is established (or has failed) when the socket becomes writable. */
        ev::io connecting;
        void onConnected(ev::io &, int);

        /* Gives up on a server that does not answer */
        ev::timer connectTimer;
        void onConnectTimeout(ev::timer &, int);

        /* Why connectTimer ends the attempt. 0: already logged */
        int connectError = 0;

        /* End the attempt from the event loop, start() must not delete this */
        void failLater(int error);

        /* Close the socket. Try again later if the server still allows restarts (-r), otherwise terminate */
        void connectionFailed(int error);
        ev::timer retryTimer;
        void onRetry(ev::timer &, int);

        static constexpr double connectTimeoutSeconds = 10;
        static constexpr double retryDelaySeconds     = 10;

        void extractRemoteId(const std::string &name, std::string &o_host, int &o_port, std::string &o_dev) const;

    protected:
        RemoteDvrInfo(const RemoteDvrInfo &model);

    public:
        std::string host;
        int port;

        RemoteDvrInfo();
        virtual ~RemoteDvrInfo();

        void start() override;

        RemoteDvrInfo * clone() const override;

        const std::string remoteServerUid() const override
        {
            return std::string(host) + ":" + std::to_string(port);
        }
};
