/*******************************************************************************
  Copyright(c) 2022 Ludovic Pollet. All rights reserved.

 This library is free software; you can redistribute it and/or
 modify it under the terms of the GNU Library General Public
 License version 2 as published by the Free Software Foundation.

 This library is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 Library General Public License for more details.

 You should have received a copy of the GNU Library General Public License
 along with this library; see the file COPYING.LIB.  If not, write to
 the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 Boston, MA 02110-1301, USA.
*******************************************************************************/

#include <stdexcept>
#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <system_error>
#include <chrono>
#include <string>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

#include "gtest/gtest.h"

#include "utils.h"

#include "SharedBuffer.h"
#include "DriverMock.h"
#include "IndiServerController.h"
#include "IndiClientMock.h"

// Repeat blob operation for more stress
#define BLOB_REPEAT_COUNT 5

TEST(IndiserverSingleDriver, MissingDriver)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;

    setupSigPipe();

    std::string fakeDriverPath = std::string(FAKEDRIVER_PATH) + "-not-existing";

    // Start indiserver with one instance, repeat 0
    indiServer.startDriver(fakeDriverPath);
    fprintf(stderr, "indiserver started\n");

    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}

TEST(IndiserverSingleDriver, ReplyToPing)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;

    setupSigPipe();

    fakeDriver.setup();

    std::string fakeDriverPath = FAKEDRIVER_PATH;

    // Start indiserver with one instance, repeat 0
    indiServer.startDriver(fakeDriverPath);
    fprintf(stderr, "indiserver started\n");

    fakeDriver.waitEstablish();
    fprintf(stderr, "fake driver started\n");

    fakeDriver.cnx.expectXml("<getProperties version='1.7'/>");
    fprintf(stderr, "getProperties received");

    // Establish a client & send ping
    IndiClientMock client;
    client.connect(indiServer);

    // Send ping from driver
    fakeDriver.cnx.send("<pingRequest uid='1'/>\n");
    fakeDriver.cnx.expectXml("<pingReply uid='1'/>");

    client.cnx.send("<pingRequest uid='2'/>\n");
    client.cnx.expectXml("<pingReply uid='2'/>\n");

    fakeDriver.cnx.send("<pingRequest uid='3'/>\n");
    fakeDriver.cnx.expectXml("<pingReply uid='3'/>\n");

    client.cnx.send("<pingRequest uid='4'/>\n");
    client.cnx.expectXml("<pingReply uid='4'/>\n");

    fakeDriver.terminateDriver();

    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}


static void startFakeDev(IndiServerController &indiServer)
{
    setupSigPipe();

    std::string fakeDriverPath = FAKEDRIVER_PATH;

    // Start indiserver with one instance, repeat 0
    indiServer.startDriver(fakeDriverPath);
    fprintf(stderr, "indiserver started\n");
}


static void establishDriver(IndiServerController &indiServer, DriverMock &fakeDriver, const std::string & name) {
    (void)indiServer;
    fakeDriver.waitEstablish();
    fprintf(stderr, "fake driver started\n");

    fakeDriver.cnx.expectXml("<getProperties version='1.7'/>");
    fprintf(stderr, "getProperties received\n");

    // Give one props to the driver
    fakeDriver.cnx.send("<defBLOBVector device='" + name + "' name='testblob' label='test label' group='test_group' state='Idle' perm='ro' timeout='100' timestamp='2018-01-01T00:00:00'>\n");
    fakeDriver.cnx.send("<defBLOB name='content' label='content'/>\n");
    fakeDriver.cnx.send("</defBLOBVector>\n");
}

static void startFakeDev1(IndiServerController &indiServer, DriverMock &fakeDriver)
{
    fakeDriver.setup();
    startFakeDev(indiServer);
    establishDriver(indiServer, fakeDriver, "fakeDev1");
}

static void addDriver(IndiServerController &indiServer, DriverMock &fakeDriver, const std::string & name)
{
    fakeDriver.setup();

    std::string fakeDriverPath = FAKEDRIVER_PATH;

    indiServer.addDriver(fakeDriverPath);

    establishDriver(indiServer, fakeDriver, name);
}


void connectFakeDev1Client(IndiServerController &, DriverMock &fakeDriver, IndiClientMock &indiClient)
{
    fprintf(stderr, "Client asks properties\n");
    indiClient.cnx.send("<getProperties version='1.7'/>\n");
    fakeDriver.cnx.expectXml("<getProperties version='1.7'/>");

    fprintf(stderr, "Driver sends properties\n");
    fakeDriver.cnx.send("<defBLOBVector device='fakedev1' name='testblob' label='test label' group='test_group' state='Idle' perm='ro' timeout='100' timestamp='2018-01-01T00:00:00'>\n");
    fakeDriver.cnx.send("<defBLOB name='content' label='content'/>\n");
    fakeDriver.cnx.send("</defBLOBVector>\n");

    fprintf(stderr, "Client receive properties\n");
    indiClient.cnx.expectXml("<defBLOBVector device=\"fakedev1\" name=\"testblob\" label=\"test label\" group=\"test_group\" state=\"Idle\" perm=\"ro\" timeout=\"100\" timestamp=\"2018-01-01T00:00:00\">");
    indiClient.cnx.expectXml("<defBLOB name=\"content\" label=\"content\"/>");
    indiClient.cnx.expectXml("</defBLOBVector>");
}

TEST(IndiserverSingleDriver, DontLeakFds)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    fakeDriver.ping();
    int fdCountIdle = indiServer.getOpenFdCount();
#ifdef ENABLE_INDI_SHARED_MEMORY
    indiClient.connectUnix(indiServer.getUnixSocketPath());
    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle + 1, "First unix connection");
    indiClient.close();

    // Make sur the server processed the close as well.
    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle, "First unix connection released");

    indiClient.connectUnix(indiServer.getUnixSocketPath());
    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle + 1, "Second unix connection");
    indiClient.close();

    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle, "Second unix connection released");

#endif // ENABLE_INDI_SHARED_MEMORY

    indiClient.connectTcp("127.0.0.1", indiServer.getTcpPort());
    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle + 1, "First tcp connection");
    indiClient.close();

    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle, "First tcp connection released");

    indiClient.connectTcp("127.0.0.1", indiServer.getTcpPort());
    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle + 1, "Second tcp connection");
    indiClient.close();

    fakeDriver.ping();
    indiServer.checkOpenFdCount(fdCountIdle, "First tcp connection released");
}


TEST(IndiserverSingleDriver, DontForwardUnaskedBlobDefToClient)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connect(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Driver send new blob value\n");
    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='21' format='.fits' enclen='29'>\n");
    fakeDriver.cnx.send("MDEyMzQ1Njc4OTAxMjM0NTY3ODkK\n");
    fakeDriver.cnx.send("</oneBLOB>\n");
    fakeDriver.cnx.send("</setBLOBVector>\n");
    fakeDriver.ping();

    fprintf(stderr, "Client don't receive blob\n");
    indiClient.ping();

    fakeDriver.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}

TEST(IndiserverSingleDriver, DontForwardOtherBlobDefToClient)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connect(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Client ask blobs\n");
    indiClient.cnx.send("<enableBLOB device='fakedev1' name='testblob2'>Also</enableBLOB>\n");
    indiClient.ping();


    fprintf(stderr, "Driver send new blob value\n");
    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='21' format='.fits' enclen='29'>\n");
    fakeDriver.cnx.send("MDEyMzQ1Njc4OTAxMjM0NTY3ODkK\n");
    fakeDriver.cnx.send("</oneBLOB>\n");
    fakeDriver.cnx.send("</setBLOBVector>\n");
    fakeDriver.ping();

    fprintf(stderr, "Client don't receive blob\n");
    indiClient.ping();

    fakeDriver.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}

TEST(IndiserverSingleDriver, DropMisbehavingDriver)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connect(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Client ask blobs\n");
    indiClient.cnx.send("<enableBLOB device='fakedev1' name='testblob'>Also</enableBLOB>\n");
    indiClient.ping();

    fprintf(stderr, "Driver send new blob value - without actual attachment\n");
    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='21' format='.fits' attached='true'/>\n");
    fakeDriver.cnx.send("</setBLOBVector>\n");

    indiServer.waitProcessEnd(1);
}

TEST(IndiserverSingleDriver, ForwardBase64BlobToIPClient)
{
    // This tests decoding of base64 by driver
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connectTcp(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Client ask blobs\n");
    indiClient.cnx.send("<enableBLOB device='fakedev1' name='testblob'>Also</enableBLOB>\n");
    indiClient.ping();

    fprintf(stderr, "Driver send new blob value\n");
    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='20' format='.fits' enclen='29'>\n");
    fakeDriver.cnx.send("MDEyMzQ1Njc4OTAxMjM0NTY3ODkK\n");
    fakeDriver.cnx.send("</oneBLOB>\n");
    fakeDriver.cnx.send("</setBLOBVector>\n");
    fakeDriver.ping();

    fprintf(stderr, "Client receive blob\n");
    indiClient.cnx.allowBufferReceive(true);
    indiClient.cnx.expectXml("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>");
    indiClient.cnx.expectXml("<oneBLOB name='content' size='20' format='.fits' enclen='29'>");
    indiClient.cnx.expect("\nMDEyMzQ1Njc4OTAxMjM0NTY3ODkK");
    indiClient.cnx.expectXml("</oneBLOB>\n");
    indiClient.cnx.expectXml("</setBLOBVector>");

    fakeDriver.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}


TEST(IndiserverSingleDriver, SnoopDriverPropertie)
{
    // This tests snooping simple property from driver to driver
    DriverMock fakeDriver;
    IndiServerController indiServer;
    indiServer.setFifo(true);
    startFakeDev1(indiServer, fakeDriver);

    DriverMock snoopDriver;
    addDriver(indiServer, snoopDriver, "snoopDriver");

    fakeDriver.ping();
    snoopDriver.ping();

    snoopDriver.cnx.send("<getProperties version='1.7' device='fakedev1' name='testnumber1'/>\n");

    snoopDriver.ping();
    fakeDriver.ping();

    fakeDriver.cnx.send("<defNumberVector device='fakedev1' name='testnumber1' label='test label' group='test_group' state='Idle' perm='rw' timeout='100' timestamp='2018-01-01T00:00:00'>\n");
    fakeDriver.cnx.send("<defNumber name='content' label='content' min='0' max='100' step='1'>50</defNumber>\n");
    fakeDriver.cnx.send("</defNumberVector>\n");

    snoopDriver.cnx.expectXml("<defNumberVector device='fakedev1' name='testnumber1' label='test label' group='test_group' state='Idle' perm='rw' timeout='100' timestamp='2018-01-01T00:00:00'>");
    snoopDriver.cnx.expectXml("<defNumber name='content' label='content' min='0' max='100' step='1'>");
    snoopDriver.cnx.expect("\n50");
    snoopDriver.cnx.expectXml("</defNumber>");
    snoopDriver.cnx.expectXml("</defNumberVector>");

    fakeDriver.terminateDriver();
    snoopDriver.terminateDriver();

    indiServer.kill();
    indiServer.join();
}


#define DUMMY_BLOB_SIZE 64

#ifdef ENABLE_INDI_SHARED_MEMORY

TEST(IndiserverSingleDriver, ForwardBase64BlobToUnixClient)
{
    // This tests decoding of base64 by driver
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connectUnix(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Client ask blobs\n");
    indiClient.cnx.send("<enableBLOB device='fakedev1' name='testblob'>Also</enableBLOB>\n");
    indiClient.ping();

    fprintf(stderr, "Driver send new blob value\n");
    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='20' format='.fits' enclen='29'>\n");
    fakeDriver.cnx.send("MDEyMzQ1Njc4OTAxMjM0NTY3ODkK\n");
    fakeDriver.cnx.send("</oneBLOB>\n");
    fakeDriver.cnx.send("</setBLOBVector>\n");
    fakeDriver.ping();

    fprintf(stderr, "Client receive blob\n");
    indiClient.cnx.allowBufferReceive(true);
    indiClient.cnx.expectXml("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>");
    indiClient.cnx.expectXml("<oneBLOB name='content' size='20' format='.fits' attached='true'/>");
    indiClient.cnx.expectXml("</setBLOBVector>");

    SharedBuffer receivedFd;
    indiClient.cnx.expectBuffer(receivedFd);
    indiClient.cnx.allowBufferReceive(false);

    EXPECT_GE( receivedFd.getSize(), 20);

    fakeDriver.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}

void driverSendAttachedBlob(DriverMock &fakeDriver, ssize_t size)
{
    fprintf(stderr, "Driver send new blob value as attachment\n");

    // Allocate more memory than asked (simulate kernel BSD kernel rounding up)
    ssize_t physical_size=0x10000;
    if (physical_size < size) {
        physical_size = size;
    }

    // The attachment must be done before EOF
    SharedBuffer fd;
    fd.allocate(physical_size);

    char * buffer = (char*)malloc(physical_size);
    for(auto i = 0; i < physical_size; ++i)
    {
        buffer[i] = {(char)('0' + (i % 10))};
    }
    fd.write(buffer, 0, physical_size);
    free(buffer);

    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='" + std::to_string(size) + "' format='.fits' attached='true'/>\n", fd);
    fakeDriver.cnx.send("</setBLOBVector>");

    fd.release();

/*#else
    fakeDriver.cnx.send("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>\n");
    fakeDriver.cnx.send("<oneBLOB name='content' size='" + std::to_string(size) + "' format='.fits'>\n");
    fakeDriver.cnx.send("MDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIzNDU2Nzg5MDE=\n");
    fakeDriver.cnx.send("</oneBLOB>\n");
    fakeDriver.cnx.send("</setBLOBVector>");
#endif
*/

    fakeDriver.ping();
}

TEST(IndiserverSingleDriver, ForwardAttachedBlobToUnixClient)
{
    // This tests attached blob pass through
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connectUnix(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Client ask blobs\n");
    indiClient.cnx.send("<enableBLOB device='fakedev1' name='testblob'>Also</enableBLOB>\n");
    // This ping ensures enableBLOB is handled before the blob is received

    for(int i = 0; i < BLOB_REPEAT_COUNT; ++i) {
        indiClient.ping();


        ssize_t size = 32;
        driverSendAttachedBlob(fakeDriver, size);

        // Now receive on client side
        fprintf(stderr, "Client receive blob\n");
        indiClient.cnx.allowBufferReceive(true);
        indiClient.cnx.expectXml("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>");
        indiClient.cnx.expectXml("<oneBLOB name='content' size='" + std::to_string(size) + "' format='.fits' attached='true'/>");
        indiClient.cnx.expectXml("</setBLOBVector>");

        SharedBuffer receivedFd;
        indiClient.cnx.expectBuffer(receivedFd);
        indiClient.cnx.allowBufferReceive(false);

        EXPECT_GE( receivedFd.getSize(), size);
    }

    fakeDriver.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}

TEST(IndiserverSingleDriver, ForwardAttachedBlobToIPClient)
{
    // This tests base64 encoding by server
    DriverMock fakeDriver;
    IndiServerController indiServer;

    startFakeDev1(indiServer, fakeDriver);

    IndiClientMock indiClient;

    indiClient.connectTcp(indiServer);

    connectFakeDev1Client(indiServer, fakeDriver, indiClient);

    fprintf(stderr, "Client ask blobs\n");
    indiClient.cnx.send("<enableBLOB device='fakedev1' name='testblob'>Also</enableBLOB>\n");

    for(int i = 0; i < BLOB_REPEAT_COUNT; ++i) {
        indiClient.ping();

        ssize_t size = 32;
        driverSendAttachedBlob(fakeDriver, size);

        // Now receive on client side
        fprintf(stderr, "Client receive blob\n");
        indiClient.cnx.expectXml("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>");
        indiClient.cnx.expectXml("<oneBLOB name='content' size='" + std::to_string(size) + "' format='.fits'>");
        // FIXME: get this from size
        indiClient.cnx.expect("\nMDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIzNDU2Nzg5MDE=");
        indiClient.cnx.expectXml("</oneBLOB>");
        indiClient.cnx.expectXml("</setBLOBVector>");
    }
    fakeDriver.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.waitProcessEnd(1);
}


TEST(IndiserverSingleDriver, ForwardAttachedBlobToDriver)
{
    // This tests attached blob pass through
    DriverMock fakeDriver;
    IndiServerController indiServer;
    indiServer.setFifo(true);
    startFakeDev1(indiServer, fakeDriver);

    DriverMock snoopDriver;
    addDriver(indiServer, snoopDriver, "snoopDriver");

    fakeDriver.ping();
    snoopDriver.ping();

    snoopDriver.cnx.send("<getProperties version='1.7' device='fakedev1' name='testblob'/>\n");
    snoopDriver.cnx.send("<enableBLOB device='fakedev1' name='testblob'>Also</enableBLOB>\n");
    snoopDriver.ping();

    ssize_t size = 10000;
    driverSendAttachedBlob(fakeDriver, size);

#if 0
    // Until proper support by drivers, indiserver converts to base64 for that path
    snoopDriver.cnx.allowBufferReceive(true);
    snoopDriver.cnx.expectXml("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>");
    snoopDriver.cnx.expectXml("<oneBLOB name='content' size='32' format='.fits' attached='true'/>\n");
    snoopDriver.cnx.expectXml("</setBLOBVector>");

    SharedBuffer receivedFd;
    snoopDriver.cnx.expectBuffer(receivedFd);
    snoopDriver.cnx.allowBufferReceive(false);
    EXPECT_GE( receivedFd.getSize(), 32);
#else
    snoopDriver.cnx.expectXml("<setBLOBVector device='fakedev1' name='testblob' timestamp='2018-01-01T00:01:00'>");
    snoopDriver.cnx.expectXml("<oneBLOB name='content' size='" + std::to_string(size) + "' format='.fits'>\n");
    std::string base64 = snoopDriver.cnx.expectBase64();
    EXPECT_EQ(base64.size(), static_cast<size_t>(size * 4 / 3 + 9 + (size / 800000)));
    snoopDriver.cnx.expectXml("</oneBLOB>\n");
    snoopDriver.cnx.expectXml("</setBLOBVector>");
#endif

    fakeDriver.terminateDriver();
    snoopDriver.terminateDriver();
    // fakeSnooper.terminateDriver();
    // Exit code 1 is expected when driver stopped
    indiServer.kill();
    indiServer.join();
}


#endif

// A remote driver that cannot be reached must not take down a server that serves other drivers
TEST(IndiserverSingleDriver, UnreachableRemoteDriverKeepsServerRunning)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;
    indiServer.setFifo(true);
    startFakeDev1(indiServer, fakeDriver);

    // Nothing listens on port 1, and the .invalid domain never resolves
    indiServer.addDriver("remotedev@127.0.0.1:1");
    indiServer.addDriver("otherdev@unknown.invalid:7624");

    // Give the server time to read the FIFO and to fail on both connections
    sleep(1);

    fakeDriver.ping();

    IndiClientMock indiClient;
    indiClient.connect(indiServer);
    indiClient.ping();

    indiServer.kill();
    indiServer.join();
}

// Without a FIFO and without any other driver there is nothing left to serve
TEST(IndiserverSingleDriver, UnreachableOnlyRemoteDriverEndsServer)
{
    IndiServerController indiServer;

    setupSigPipe();

    indiServer.startDriver("remotedev@127.0.0.1:1");
    indiServer.waitProcessEnd(1);
}

// A server that does not answer a connection request at all: on Linux a listener whose backlog is full drops
// further requests, like a firewall or a computer that hangs. Other systems may refuse them instead.
#ifdef __linux__
namespace
{
struct MuteServer
{
    int listener;
    int filler[3];
    std::string port;

    MuteServer()
    {
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(addr);

        listener = socket(AF_INET, SOCK_STREAM, 0);
        if (listener < 0 || bind(listener, (sockaddr *)&addr, sizeof(addr)) < 0 || listen(listener, 0) < 0 ||
                getsockname(listener, (sockaddr *)&addr, &length) < 0)
            throw std::system_error(errno, std::generic_category(), "mute server");
        port = std::to_string(ntohs(addr.sin_port));

        for (int &fd : filler)
        {
            fd = socket(AF_INET, SOCK_STREAM, 0);
            fcntl(fd, F_SETFL, O_NONBLOCK);
            connect(fd, (sockaddr *)&addr, sizeof(addr));
        }
        usleep(200000);
    }

    // Start answering: accept until the connection that says getProperties shows up
    std::string firstMessage()
    {
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            pollfd waiting{listener, POLLIN, 0};
            if (poll(&waiting, 1, 8000) <= 0)
                break;
            int fd = accept(listener, nullptr, nullptr);
            pollfd data{fd, POLLIN, 0};
            char buffer[1024];
            ssize_t got = poll(&data, 1, 1000) > 0 ? read(fd, buffer, sizeof(buffer)) : 0;
            if (got > 0)
            {
                close(fd);
                return std::string(buffer, got);
            }
            close(fd);
        }
        return "";
    }

    ~MuteServer()
    {
        for (int fd : filler)
            close(fd);
        close(listener);
    }
};

double secondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
}

// While a remote server does not answer, the others have to be served
TEST(IndiserverSingleDriver, UnansweredRemoteDriverDoesNotBlockServer)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;
    MuteServer mute;
    indiServer.setFifo(true);
    startFakeDev1(indiServer, fakeDriver);

    indiServer.addDriver("remotedev@127.0.0.1:" + mute.port);
    sleep(1);

    auto start = std::chrono::steady_clock::now();
    fakeDriver.ping();
    IndiClientMock indiClient;
    indiClient.connect(indiServer);
    indiClient.ping();
    EXPECT_LT(secondsSince(start), 3.0);

    // Still served after the attempt has been given up
    sleep(11);
    start = std::chrono::steady_clock::now();
    indiClient.ping();
    EXPECT_LT(secondsSince(start), 3.0);

    indiServer.kill();
    indiServer.join();
}

// What is said to a remote driver while its connection is being made reaches it afterwards
TEST(IndiserverSingleDriver, MessagesForRemoteDriverAreSentOnceConnected)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;
    MuteServer mute;
    indiServer.setFifo(true);
    startFakeDev1(indiServer, fakeDriver);

    indiServer.addDriver("remotedev@127.0.0.1:" + mute.port);
    sleep(2);

    std::string message = mute.firstMessage();
    EXPECT_NE(message.find("getProperties"), std::string::npos) << message;
    EXPECT_NE(message.find("remotedev"), std::string::npos) << message;

    indiServer.kill();
    indiServer.join();
}
#endif

namespace
{
// A port for a remote server. It refuses connections until listen() is called.
struct LaterServer
{
    int listener;
    std::string port;

    LaterServer()
    {
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(addr);
        listener = socket(AF_INET, SOCK_STREAM, 0);
        if (listener < 0 || bind(listener, (sockaddr *)&addr, sizeof(addr)) < 0 ||
                getsockname(listener, (sockaddr *)&addr, &length) < 0)
            throw std::system_error(errno, std::generic_category(), "later server");
        port = std::to_string(ntohs(addr.sin_port));
    }

    void listenNow()
    {
        if (::listen(listener, 5) < 0)
            throw std::system_error(errno, std::generic_category(), "listen");
    }

    // What the server sends once it is connected, empty if nobody connects within the given time
    std::string firstMessage(int seconds)
    {
        pollfd waiting{listener, POLLIN, 0};
        if (poll(&waiting, 1, seconds * 1000) <= 0)
            return "";
        int fd = accept(listener, nullptr, nullptr);
        pollfd data{fd, POLLIN, 0};
        char buffer[1024];
        ssize_t got = poll(&data, 1, 2000) > 0 ? read(fd, buffer, sizeof(buffer)) : 0;
        close(fd);
        return got > 0 ? std::string(buffer, got) : "";
    }

    ~LaterServer()
    {
        close(listener);
    }
};
}

// A remote server that is not there yet is tried again, as often as -r allows
TEST(IndiserverSingleDriver, RemoteDriverIsConnectedOnceItsServerAppears)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;
    LaterServer remote;
    indiServer.setFifo(true);
    indiServer.setMaxRestarts(10);
    startFakeDev1(indiServer, fakeDriver);

    indiServer.addDriver("remotedev@127.0.0.1:" + remote.port);
    sleep(2);
    remote.listenNow();

    std::string message = remote.firstMessage(20);
    EXPECT_NE(message.find("getProperties"), std::string::npos) << message;
    EXPECT_NE(message.find("remotedev"), std::string::npos) << message;

    indiServer.kill();
    indiServer.join();
}

// The attempts end: without anything else to serve, the server ends after the last one
TEST(IndiserverSingleDriver, UnreachableRemoteDriverIsGivenUpAfterMaximumRestarts)
{
    IndiServerController indiServer;
    indiServer.setMaxRestarts(1);

    setupSigPipe();

    auto start = std::chrono::steady_clock::now();
    indiServer.startDriver("remotedev@127.0.0.1:1");
    indiServer.waitProcessEnd(1);

    // one attempt, a pause, one more attempt
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT_GT(seconds, 8.0);
    EXPECT_LT(seconds, 30.0);
}

// Stopping the driver through the FIFO also ends the attempts
TEST(IndiserverSingleDriver, StoppedRemoteDriverIsNotTriedAgain)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;
    LaterServer remote;
    indiServer.setFifo(true);
    indiServer.setMaxRestarts(10);
    startFakeDev1(indiServer, fakeDriver);

    const std::string driver = "remotedev@127.0.0.1:" + remote.port;
    indiServer.addDriver(driver);
    sleep(2);
    indiServer.stopDriver(driver);
    sleep(1);
    remote.listenNow();

    EXPECT_EQ(remote.firstMessage(14), "");

    fakeDriver.ping();
    indiServer.kill();
    indiServer.join();
}

// The name of the remote host is looked up without blocking the server
TEST(IndiserverSingleDriver, RemoteDriverGivenByHostNameIsConnected)
{
    DriverMock fakeDriver;
    IndiServerController indiServer;
    LaterServer remote;
    remote.listenNow();
    indiServer.setFifo(true);
    startFakeDev1(indiServer, fakeDriver);

    indiServer.addDriver("remotedev@localhost:" + remote.port);

    std::string message = remote.firstMessage(10);
    EXPECT_NE(message.find("getProperties"), std::string::npos) << message;

    indiServer.kill();
    indiServer.join();
}
