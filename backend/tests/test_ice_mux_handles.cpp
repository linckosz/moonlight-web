/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * A stream worker that takes the server's shared sockets itself
 * (streaming/IceMuxHandles): what it copies out of another process is a UDP
 * socket bound to the port it was told, or it is closed. Checked in this
 * process, and from a second one started for it, which is how a worker and
 * its server stand.
 */
// Winsock first: nothing below may bring the older one in ahead of it
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "test_framework.h"
#include "network/IceMux.h"
#include "network/RouterPortPools.h"
#include "streaming/IceMuxHandles.h"
#include "streaming/StreamWorkerHost.h"

#include <QString>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

/// Whose process a worker is decides whether it gets the shared sockets, and
/// how (StreamWorkerHost::muxHandoverFor).
void whoGetsTheSockets()
{
    SECTION("IceMux: which worker gets the shared sockets, by the way it is started");
    using Launch = StreamWorkerHost::Launch;
    using Handover = StreamWorkerHost::MuxHandover;
    // This process's own account, at its own level: handed
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::Plain, false) == Handover::Handed);
    // Above this process, which may not open it: it takes them itself
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::TaskElevated, false) == Handover::Taken);
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::ServiceAsSystem, false) == Handover::Taken);
    // The sign-in screen's worker is that service's too
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::SignInScreen, false) == Handover::Taken);
    // The user sitting at the console: handed when that is the account the
    // installation was made by, none for any other account
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::ConsoleAsUser, false) == Handover::None);
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::ConsoleAsUser, true) == Handover::Handed);
    // The owner's verdict is the console launch's alone: the others are as
    // they are whatever it says
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::Plain, true) == Handover::Handed);
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::TaskElevated, true) == Handover::Taken);
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::ServiceAsSystem, true) == Handover::Taken);
    CHECK(StreamWorkerHost::muxHandoverFor(Launch::SignInScreen, true) == Handover::Taken);

    // A worker is handed the TCP connections the server takes for it exactly
    // when it has the shared ports: no channel for one in the console session
    // on another account than the owner's, and no connection ever reaches it
    CHECK(!StreamWorkerHost::tcpHandoverFor(Launch::ConsoleAsUser, false));
    CHECK(StreamWorkerHost::tcpHandoverFor(Launch::ConsoleAsUser, true));
    for (const bool owner : {false, true}) {
        CHECK(StreamWorkerHost::tcpHandoverFor(Launch::Plain, owner));
        CHECK(StreamWorkerHost::tcpHandoverFor(Launch::TaskElevated, owner));
        CHECK(StreamWorkerHost::tcpHandoverFor(Launch::ServiceAsSystem, owner));
        CHECK(StreamWorkerHost::tcpHandoverFor(Launch::SignInScreen, owner));
    }

    SECTION("IceMux: which stream is counted on the shared ports before it starts");
    // What the server asks before it decides whether a stream needs a router
    // hole of its own. The guests' shared feed never; the sign-in screen's
    // worker always, whoever sits at the console
    const auto shares = [](bool feed, bool signInScreen, bool consoleAsUser, bool ownerAtConsole) {
        return StreamWorkerHost::sharesPortsFor(feed, signInScreen, consoleAsUser, ownerAtConsole);
    };
    for (const bool owner : {false, true}) {
        CHECK(!shares(true, false, false, owner));
        CHECK(!shares(true, true, false, owner));
        CHECK(!shares(true, false, true, owner));
        CHECK(shares(false, true, false, owner));
        CHECK(shares(false, true, true, owner));
        // A plain child, or one the service or the task raises
        CHECK(shares(false, false, false, owner));
    }
    // A service's worker in the console session: the owner's account alone
    CHECK(!shares(false, false, true, false));
    CHECK(shares(false, false, true, true));

    SECTION("IceMuxHandles: the descriptors a server starts a worker with");
    using mw::icemuxhandles::descriptorsToHand;
#ifdef _WIN32
    // Nothing is handed that way on Windows
    CHECK(descriptorsToHand({5, 7}).empty());
#else
    CHECK(descriptorsToHand({5, 7}) == std::vector<int>({5, 7}));
    CHECK(descriptorsToHand({3, 4, 5, 6}) == std::vector<int>({3, 4, 5, 6}));
    // None, or more than a worker takes
    CHECK(descriptorsToHand({}).empty());
    CHECK(descriptorsToHand({3, 4, 5, 6, 7}).empty());
    // The child's own standard channels by the time it starts
    for (const uint64_t standard : {uint64_t(0), uint64_t(1), uint64_t(2)}) {
        CHECK(descriptorsToHand({standard}).empty());
        CHECK(descriptorsToHand({5, standard}).empty());
    }
    // No descriptor's number, and the same twice: none of the lot
    CHECK(descriptorsToHand({5, uint64_t(1) << 31}).empty());
    CHECK(descriptorsToHand({~uint64_t(0), 5}).empty());
    CHECK(descriptorsToHand({5, 6, 5}).empty());
#endif
}

#ifdef _WIN32
using NativeSocket = SOCKET;
using NativeLength = int;
#else
using NativeSocket = int;
using NativeLength = socklen_t;
#endif

void closeNative(NativeSocket s)
{
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

/// A UDP socket bound to a loopback port of its own, made the plain way.
NativeSocket plainUdp(uint16_t* port)
{
    const NativeSocket s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    NativeLength length = sizeof(a);
    bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a));
    getsockname(s, reinterpret_cast<sockaddr*>(&a), &length);
    *port = ntohs(a.sin_port);
    return s;
}

bool sendThree(NativeSocket from, uint16_t toPort, const char* what)
{
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port = htons(toPort);
    return sendto(from, what, 3, 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 3;
}

/// The first byte of what `s` receives within `ms`, -1 when nothing comes.
int firstByteWithin(NativeSocket s, int ms, uint16_t* fromPort = nullptr)
{
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(s, &readable);
    timeval wait{ms / 1000, (ms % 1000) * 1000};
    if (select(static_cast<int>(s) + 1, &readable, nullptr, nullptr, &wait) <= 0) return -1;
    char got[16];
    sockaddr_in from{};
    NativeLength length = sizeof(from);
    if (recvfrom(s, got, sizeof(got), 0, reinterpret_cast<sockaddr*>(&from), &length) <= 0)
        return -1;
    if (fromPort) *fromPort = ntohs(from.sin_port);
    return got[0];
}

/// Whether `s` has something to read within `ms`.
bool firstReadable(NativeSocket s, int ms)
{
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(s, &readable);
    timeval wait{ms / 1000, (ms % 1000) * 1000};
    return select(static_cast<int>(s) + 1, &readable, nullptr, nullptr, &wait) > 0;
}

/// A worker's feed: its own port, its server's hop socket and nobody else,
/// and nothing the worker starts.
void theFeed()
{
    SECTION("IceMuxHandles: a feed hears its server's hop socket and nothing else");
    using mw::icemuxhandles::kNoSocket;
    using mw::icemuxhandles::openFeed;
    uint16_t hopPort = 0, strangerPort = 0, feedPort = 0, otherPort = 0;
    const NativeSocket hop = plainUdp(&hopPort);
    const NativeSocket stranger = plainUdp(&strangerPort);
    const uintptr_t feed = openFeed(hopPort, &feedPort);
    CHECK(feed != kNoSocket);
    if (feed != kNoSocket) {
        const auto mine = static_cast<NativeSocket>(feed);
        CHECK(feedPort != 0 && feedPort != hopPort);
        // Another sender to that port is not heard; the hop is
        CHECK(sendThree(stranger, feedPort, "no!"));
        CHECK(firstByteWithin(mine, 300) == -1);
        CHECK(sendThree(hop, feedPort, "yes"));
        CHECK(firstByteWithin(mine, 2000) == 'y');
#ifdef _WIN32
        DWORD flags = HANDLE_FLAG_INHERIT;
        CHECK(GetHandleInformation(reinterpret_cast<HANDLE>(feed), &flags) != 0);
        CHECK((flags & HANDLE_FLAG_INHERIT) == 0);
#else
        CHECK((fcntl(mine, F_GETFD) & FD_CLOEXEC) != 0);
#endif
        // Each agent of a worker has a feed of its own
        const uintptr_t second = openFeed(hopPort, &otherPort);
        CHECK(second != kNoSocket && otherPort != 0 && otherPort != feedPort);
        if (second != kNoSocket) closeNative(static_cast<NativeSocket>(second));
        closeNative(mine);
    }
    closeNative(hop);
    closeNative(stranger);
}

/// A TCP connection on the loopback: the listener it came in by, the end
/// that listener accepted (what a server hands a worker) and the end that
/// dialled.
struct Connection
{
    NativeSocket listener = static_cast<NativeSocket>(-1);
    NativeSocket accepted = static_cast<NativeSocket>(-1);
    NativeSocket dialled = static_cast<NativeSocket>(-1);
    uint16_t port = 0;

    bool make()
    {
        listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        NativeLength length = sizeof(a);
        if (bind(listener, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) != 0 ||
            listen(listener, 4) != 0 ||
            getsockname(listener, reinterpret_cast<sockaddr*>(&a), &length) != 0)
            return false;
        port = ntohs(a.sin_port);
        dialled = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(dialled, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) != 0) return false;
        accepted = accept(listener, nullptr, nullptr);
        return accepted != static_cast<NativeSocket>(-1);
    }

    void closeAll()
    {
        for (NativeSocket* s : {&listener, &accepted, &dialled}) {
            if (*s != static_cast<NativeSocket>(-1)) closeNative(*s);
            *s = static_cast<NativeSocket>(-1);
        }
    }
};

#ifndef _WIN32
/// A message as no server sends it: `size` bytes and `count` descriptors.
bool rawMessage(int channel, const char* bytes, size_t size, const int* fds, size_t count)
{
    iovec part;
    part.iov_base = const_cast<char*>(bytes);
    part.iov_len = size;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 4)] = {};
    msghdr message{};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    if (count > 0 && count <= 4) {
        message.msg_control = control;
        message.msg_controllen = CMSG_SPACE(sizeof(int) * count);
        cmsghdr* carried = CMSG_FIRSTHDR(&message);
        carried->cmsg_level = SOL_SOCKET;
        carried->cmsg_type = SCM_RIGHTS;
        carried->cmsg_len = CMSG_LEN(sizeof(int) * count);
        std::memcpy(CMSG_DATA(carried), fds, sizeof(int) * count);
    }
    return sendmsg(channel, &message, 0) == static_cast<ssize_t>(size);
}

/// How many descriptors this process holds: what a refused message must not change.
int openDescriptors()
{
    int open = 0;
    for (int fd = 0; fd < 1024; ++fd)
        if (fcntl(fd, F_GETFD) != -1) ++open;
    return open;
}
#endif

/// A connection the server accepted reaches a worker by a description, a
/// copy or a message; whichever it was, it is checked the same way.
void theConnections()
{
    using mw::icemuxhandles::connectionChecked;
    using mw::icemuxhandles::kNoSocket;
    SECTION("IceMuxHandles: a connection handed to a worker is checked before it is used");
    QString why;
    Connection c;
    CHECK(c.make());
    const auto handed = static_cast<uintptr_t>(c.accepted);
    // On one of the ports this worker shares
    CHECK(connectionChecked(handed, {static_cast<uint16_t>(c.port + 1), c.port}, &why));
    // Its two ports, as both of its ends know them
    {
        using mw::icemuxhandles::connectionPorts;
        uint16_t here = 0, there = 0;
        CHECK(connectionPorts(handed, &here, &there));
        uint16_t itsOwn = 0, itsPeer = 0;
        CHECK(connectionPorts(static_cast<uintptr_t>(c.dialled), &itsOwn, &itsPeer));
        CHECK(here == c.port && itsPeer == c.port && there == itsOwn && there != 0);
        // Not of what is no connection
        CHECK(!connectionPorts(static_cast<uintptr_t>(c.listener), &here, &there));
        CHECK(!connectionPorts(kNoSocket, &here, &there));
        CHECK(!connectionPorts(handed, nullptr, &there));
    }
    // Kept from what this process starts, and never a call that waits
#ifdef _WIN32
    DWORD flags = HANDLE_FLAG_INHERIT;
    CHECK(GetHandleInformation(reinterpret_cast<HANDLE>(handed), &flags) != 0);
    CHECK((flags & HANDLE_FLAG_INHERIT) == 0);
#else
    CHECK((fcntl(c.accepted, F_GETFD) & FD_CLOEXEC) != 0);
    CHECK((fcntl(c.accepted, F_GETFL) & O_NONBLOCK) != 0);
#endif
    char none[4];
    CHECK(recv(c.accepted, none, sizeof(none), 0) < 0);
    // Still the connection it was
    CHECK(send(c.dialled, "ping", 4, 0) == 4);
    CHECK(firstByteWithin(c.accepted, 2000) == 'p');

    // On a port the worker does not share, or sharing none
    why.clear();
    CHECK(!connectionChecked(handed, {static_cast<uint16_t>(c.port + 1)}, &why));
    CHECK(!why.isEmpty());
    // The reason names a port, never an address
    CHECK(!why.contains(QStringLiteral("127.0.0.1")));
    CHECK(!connectionChecked(handed, {}, &why));
    // A listener, though it is a stream socket on the very port
    why.clear();
    CHECK(!connectionChecked(static_cast<uintptr_t>(c.listener), {c.port}, &why));
#if defined(__linux__) || defined(_WIN32)
    CHECK(why.contains(QStringLiteral("listens")));
#else
    // Refused for having no peer: SO_ACCEPTCONN does not decide there
    CHECK(why.contains(QStringLiteral("not connected")));
#endif
    // A datagram socket; a stream socket connected to nothing; no socket
    uint16_t udpPort = 0;
    const NativeSocket udp = plainUdp(&udpPort);
    CHECK(!connectionChecked(static_cast<uintptr_t>(udp), {udpPort}, &why));
    closeNative(udp);
    const NativeSocket idle = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(!connectionChecked(static_cast<uintptr_t>(idle), {c.port}, &why));
    closeNative(idle);
    CHECK(!connectionChecked(kNoSocket, {c.port}, &why));
    c.closeAll();

#ifndef _WIN32
    using mw::icemuxhandles::kFrameMax;
    using mw::icemuxhandles::kFrameMin;
    using mw::icemuxhandles::makeChannel;
    using mw::icemuxhandles::Receipt;
    using mw::icemuxhandles::receiveConnection;
    using mw::icemuxhandles::Received;
    using mw::icemuxhandles::sendConnection;

    SECTION("IceMuxHandles: a connection crosses to the worker as one message");
    char frame[kFrameMax];
    for (size_t i = 0; i < sizeof(frame); ++i)
        frame[i] = static_cast<char>(i);
    {
        int serverEnd = -1, workerEnd = -1;
        CHECK(makeChannel(&serverEnd, &workerEnd));
        CHECK((fcntl(serverEnd, F_GETFD) & FD_CLOEXEC) != 0);
        CHECK((fcntl(workerEnd, F_GETFD) & FD_CLOEXEC) != 0);
        Received got;
        CHECK(receiveConnection(workerEnd, {1}, &got, &why) == Receipt::Nothing);

        Connection one;
        CHECK(one.make());
        CHECK(sendConnection(serverEnd, one.accepted, 7, frame, kFrameMin));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Connection);
        CHECK(got.feed == 7 && got.frame.size() == kFrameMin);
        CHECK(std::memcmp(got.frame.data(), frame, kFrameMin) == 0);
        const int mine = static_cast<int>(got.socket);
        CHECK(mine != one.accepted && (fcntl(mine, F_GETFD) & FD_CLOEXEC) != 0);
        // The same connection, both ways
        CHECK(send(one.dialled, "ping", 4, 0) == 4);
        CHECK(firstByteWithin(mine, 2000) == 'p');
        CHECK(send(mine, "pong", 4, 0) == 4);
        CHECK(firstByteWithin(one.dialled, 2000) == 'p');
        close(mine);
        // The longest frame, and any feed number
        CHECK(sendConnection(serverEnd, one.accepted, 0xFFFFFFFFu, frame, kFrameMax));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Connection);
        CHECK(got.feed == 0xFFFFFFFFu && got.frame.size() == kFrameMax);
        CHECK(std::memcmp(got.frame.data(), frame, kFrameMax) == 0);
        close(static_cast<int>(got.socket));
        // What the server's side does not send
        CHECK(!sendConnection(serverEnd, one.accepted, 1, frame, kFrameMin - 1));
        CHECK(!sendConnection(serverEnd, one.accepted, 1, frame, kFrameMax + 1));
        CHECK(!sendConnection(serverEnd, one.accepted, 1, nullptr, kFrameMin));
        CHECK(!sendConnection(serverEnd, -1, 1, frame, kFrameMin));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Nothing);

        SECTION("IceMuxHandles: a message that is not one connection is refused whole");
        uint16_t otherPort = 0;
        const int other = plainUdp(&otherPort);
        const int before = openDescriptors();
        // A connection on a port this worker does not share
        CHECK(sendConnection(serverEnd, one.accepted, 1, frame, kFrameMin));
        CHECK(receiveConnection(workerEnd, {static_cast<uint16_t>(one.port + 1)}, &got, &why) ==
              Receipt::Refused);
        // A descriptor that is no connection
        CHECK(sendConnection(serverEnd, other, 1, frame, kFrameMin));
        CHECK(receiveConnection(workerEnd, {otherPort}, &got, &why) == Receipt::Refused);
        // No descriptor; two of them
        char message[6 + kFrameMax + 8] = {1, 0, 0, 0, static_cast<char>(kFrameMin), 0};
        CHECK(rawMessage(serverEnd, message, 6 + kFrameMin, nullptr, 0));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Refused);
        const int two[2] = {one.accepted, one.accepted};
        CHECK(rawMessage(serverEnd, message, 6 + kFrameMin, two, 2));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Refused);
        // A length that is not the frame's, a message too short, one too long
        const int single[1] = {one.accepted};
        CHECK(rawMessage(serverEnd, message, 6 + kFrameMin + 3, single, 1));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Refused);
        CHECK(rawMessage(serverEnd, message, 3, single, 1));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Refused);
        message[4] = 0;
        message[5] = 4; // 1024
        CHECK(rawMessage(serverEnd, message, 6 + kFrameMax + 2, single, 1));
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Refused);
        // Nothing of any of them is left open here
        CHECK_EQ(openDescriptors(), before);
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Nothing);
        close(other);

        close(serverEnd);
#ifdef __linux__
        CHECK(receiveConnection(workerEnd, {one.port}, &got, &why) == Receipt::Closed);
#endif
        close(workerEnd);
        one.closeAll();
    }

    SECTION("IceMuxHandles: the worker's end of the channel, as it was left open for it");
    {
        using mw::icemuxhandles::channelInherited;
        int serverEnd = -1, workerEnd = -1;
        CHECK(makeChannel(&serverEnd, &workerEnd));
        // As it reaches the worker: open across the start, and so it would be
        // across whatever the worker starts
        fcntl(workerEnd, F_SETFD, 0);
        QString whyNot;
        CHECK(channelInherited(static_cast<uint64_t>(workerEnd), &whyNot) == workerEnd);
        CHECK((fcntl(workerEnd, F_GETFD) & FD_CLOEXEC) != 0);
        CHECK((fcntl(workerEnd, F_GETFL) & O_NONBLOCK) != 0);
        // And still the channel it was
        Connection crossing;
        CHECK(crossing.make());
        CHECK(sendConnection(serverEnd, crossing.accepted, 7, frame, kFrameMin));
        Received got;
        CHECK(receiveConnection(workerEnd, {crossing.port}, &got, &whyNot) == Receipt::Connection);
        CHECK(got.feed == 7);
        close(static_cast<int>(got.socket));
        crossing.closeAll();
        // No number a server hands; a socket of another kind; no descriptor
        // at all. Each is left as it is.
        CHECK(channelInherited(0, &whyNot) == -1 && channelInherited(2, &whyNot) == -1);
        CHECK(!whyNot.isEmpty());
        uint16_t otherPort = 0;
        const int other = plainUdp(&otherPort);
        CHECK(channelInherited(static_cast<uint64_t>(other), &whyNot) == -1);
        CHECK(fcntl(other, F_GETFD) != -1);
        closeNative(other);
        CHECK(channelInherited(static_cast<uint64_t>(other), &whyNot) == -1);
        close(serverEnd);
        close(workerEnd);
    }

    SECTION("IceMuxHandles: a worker that is gone costs a failed send, and nothing else");
    {
        int serverEnd = -1, workerEnd = -1;
        CHECK(makeChannel(&serverEnd, &workerEnd));
        Connection one;
        CHECK(one.make());
        close(workerEnd);
        // No signal ends this process: it is still here to say so
        CHECK(!sendConnection(serverEnd, one.accepted, 1, frame, kFrameMin));
        CHECK(!sendConnection(serverEnd, one.accepted, 1, frame, kFrameMin));
        // The connection is still the server's own
        CHECK(send(one.dialled, "ping", 4, 0) == 4);
        CHECK(firstByteWithin(one.accepted, 2000) == 'p');
        close(serverEnd);
        one.closeAll();
    }

    SECTION("IceMuxHandles: the connection lives on in the process it was handed to");
    {
        int serverEnd = -1, workerEnd = -1;
        CHECK(makeChannel(&serverEnd, &workerEnd));
        Connection one;
        CHECK(one.make());
        const pid_t child = fork();
        if (child == 0) {
            // The worker: it takes the connection, hears "ping", answers
            close(serverEnd);
            Received got;
            QString reason;
            if (firstReadable(workerEnd, 5000) &&
                receiveConnection(workerEnd, {one.port}, &got, &reason) == Receipt::Connection &&
                got.feed == 3 && firstByteWithin(static_cast<int>(got.socket), 5000) == 'p' &&
                send(static_cast<int>(got.socket), "pong", 4, 0) == 4)
                _exit(0);
            _exit(2);
        }
        CHECK(child > 0);
        close(workerEnd);
        CHECK(sendConnection(serverEnd, one.accepted, 3, frame, kFrameMin));
        // The server lets go of its own: the connection is the worker's alone
        closeNative(one.accepted);
        one.accepted = -1;
        CHECK(send(one.dialled, "ping", 4, 0) == 4);
        CHECK(firstByteWithin(one.dialled, 5000) == 'p');
        int status = 0;
        CHECK(waitpid(child, &status, 0) == child);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        close(serverEnd);
        one.closeAll();
    }
#endif
}

} // namespace

#ifdef _WIN32

namespace {

using mw::icemuxhandles::adopt;
using mw::icemuxhandles::kNoSocket;
using mw::icemuxhandles::Wanted;

sockaddr_in loopback(uint16_t port)
{
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(port);
    return a;
}

/// A socket of `type` bound to a loopback port of its own.
SOCKET boundSocket(int type, uint16_t* port)
{
    const SOCKET s = socket(AF_INET, type, 0);
    sockaddr_in a = loopback(0);
    int len = sizeof(a);
    bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a));
    getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
    *port = ntohs(a.sin_port);
    return s;
}

/// What `s` receives within `ms`, or -1.
int readWithin(SOCKET s, char* buffer, int size, int ms)
{
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(s, &readable);
    timeval wait{ms / 1000, (ms % 1000) * 1000};
    if (select(0, &readable, nullptr, nullptr, &wait) <= 0) return -1;
    return recv(s, buffer, size, 0);
}

QString ownImage()
{
    wchar_t path[32768];
    const DWORD size = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return QString::fromWCharArray(path, static_cast<qsizetype>(size));
}

bool isThisTest(const QString& image)
{
    return !image.isEmpty() && image.compare(ownImage(), Qt::CaseInsensitive) == 0;
}

/// Whether a handle is still one this process can use.
bool handleOpen(HANDLE h)
{
    DWORD flags = 0;
    return GetHandleInformation(h, &flags) != 0;
}

/// Whether a process this one starts gets the socket by being started.
bool inherited(uintptr_t socket)
{
    DWORD flags = 0;
    if (!GetHandleInformation(reinterpret_cast<HANDLE>(socket), &flags)) return true;
    return (flags & HANDLE_FLAG_INHERIT) != 0;
}

/// The two ways a connection reaches a worker on Windows: its description,
/// made for this process, or a copy the worker makes out of the server.
void theConnectionsTaken()
{
    using mw::icemuxhandles::kCopiesPerWindow;
    using mw::icemuxhandles::openConnection;
    using mw::icemuxhandles::Server;
    SECTION("IceMuxHandles: a connection handed by its description");
    QString why;
    Connection c;
    CHECK(c.make());
    const auto describe = [&c]() {
        WSAPROTOCOL_INFOW info{};
        std::vector<uint8_t> description;
        if (WSADuplicateSocketW(c.accepted, GetCurrentProcessId(), &info) == 0) {
            description.resize(sizeof(info));
            std::memcpy(description.data(), &info, sizeof(info));
        }
        return description;
    };
    const uintptr_t opened = openConnection(describe(), {c.port}, &why);
    CHECK(opened != kNoSocket);
    if (opened != kNoSocket) {
        CHECK(!inherited(opened));
        char got[8];
        CHECK(send(c.dialled, "ping", 4, 0) == 4);
        CHECK(readWithin(static_cast<SOCKET>(opened), got, sizeof(got), 2000) == 4);
        closesocket(static_cast<SOCKET>(opened));
    }
    // Not on a port this worker shares, or no description at all: nothing is kept
    CHECK(openConnection(describe(), {static_cast<uint16_t>(c.port + 1)}, &why) == kNoSocket);
    CHECK(!why.isEmpty());
    CHECK(openConnection({1, 2, 3}, {c.port}, &why) == kNoSocket);
    CHECK(openConnection({}, {c.port}, &why) == kNoSocket);

    SECTION("IceMuxHandles: a connection copied out of the server, which is held for the stream");
    CHECK(
        Server::open(GetCurrentProcessId(), [](const QString&) { return false; }, &why) == nullptr);
    CHECK(Server::open(0, isThisTest, &why) == nullptr);
    CHECK(Server::open(GetCurrentProcessId(), {}, &why) == nullptr);
    const auto server = Server::open(GetCurrentProcessId(), isThisTest, &why);
    CHECK(server != nullptr);
    if (server) {
        const auto number = static_cast<uint64_t>(c.accepted);
        const uintptr_t copy = server->copyConnection(number, {c.port}, &why);
        CHECK(copy != kNoSocket && copy != static_cast<uintptr_t>(c.accepted));
        if (copy != kNoSocket) {
            CHECK(!inherited(copy));
            // The server's own handle is left as it is
            CHECK(handleOpen(reinterpret_cast<HANDLE>(c.accepted)));
            char got[8];
            CHECK(send(c.dialled, "pong", 4, 0) == 4);
            CHECK(readWithin(static_cast<SOCKET>(copy), got, sizeof(got), 2000) == 4);
            closesocket(static_cast<SOCKET>(copy));
        }
        // What the server names can be anything: each is closed and none kept
        const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        CHECK(server->copyConnection(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(event)),
                                     {c.port}, &why) == kNoSocket);
        CHECK(handleOpen(event));
        CloseHandle(event);
        CHECK(server->copyConnection(static_cast<uint64_t>(c.listener), {c.port}, &why) ==
              kNoSocket);
        CHECK(server->copyConnection(number, {static_cast<uint16_t>(c.port + 1)}, &why) ==
              kNoSocket);
        CHECK(server->copyConnection(0, {c.port}, &why) == kNoSocket);
        CHECK(handleOpen(reinterpret_cast<HANDLE>(c.accepted)));

        // No more than the bound since a window opened, kept or not
        server->windowOpened();
        int taken = 0;
        for (int i = 0; i < kCopiesPerWindow + 3; ++i) {
            const uintptr_t one = server->copyConnection(number, {c.port}, &why);
            if (one == kNoSocket) continue;
            ++taken;
            closesocket(static_cast<SOCKET>(one));
        }
        CHECK_EQ(taken, kCopiesPerWindow);
        server->windowOpened();
        const uintptr_t again = server->copyConnection(number, {c.port}, &why);
        CHECK(again != kNoSocket);
        if (again != kNoSocket) closesocket(static_cast<SOCKET>(again));
    }
    c.closeAll();
}

/// This test started again as `arguments`, with or without every handle of
/// this process that can be inherited: its exit code, 99 when it did not run.
DWORD secondProcess(const std::wstring& arguments, bool withHandles)
{
    const std::wstring command = L"\"" + ownImage().toStdWString() + L"\" " + arguments;
    std::vector<wchar_t> line(command.begin(), command.end());
    line.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, withHandles ? TRUE : FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child))
        return 99;
    DWORD code = 99;
    if (WaitForSingleObject(child.hProcess, 20000) == WAIT_OBJECT_0)
        GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return code;
}

/// A TCP connection as the server holds one for an agent: taken on a shared
/// port by an IceMuxTcp, its first frame read, kept under a number. `peer` is
/// its far end.
struct KeptForAnAgent
{
    IceMuxTcp tcp;
    std::atomic<uint32_t> number{0};
    uint16_t port = 0;
    SOCKET peer = INVALID_SOCKET;

    ~KeptForAnAgent()
    {
        if (peer != INVALID_SOCKET) closesocket(peer);
    }

    bool make(uint32_t feed, uint32_t owner)
    {
        tcp.keepToLoopback();
        tcp.setDeliver([this](uint32_t, uint32_t kept) { number = kept; });
        if (!tcp.start()) return false;
        // A loopback TCP port nobody listens on
        closesocket(boundSocket(SOCK_STREAM, &port));
        if (!tcp.open(feed, "hostAAAA1234", {port}, owner)) return false;
        peer = socket(AF_INET, SOCK_STREAM, 0);
        const sockaddr_in to = loopback(port);
        if (connect(peer, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != 0) return false;
        // A Binding request that names the agent, behind its length (RFC 4571)
        const char username[] = "hostAAAA1234:peer";
        const size_t named = sizeof(username) - 1;
        const size_t padded = (named + 3) & ~size_t(3);
        std::vector<char> wire(2 + 24 + padded, 0);
        wire[1] = static_cast<char>(24 + padded);
        char* message = wire.data() + 2;
        message[1] = 1;
        message[3] = static_cast<char>(4 + padded);
        message[4] = 0x21;
        message[5] = 0x12;
        message[6] = static_cast<char>(0xA4);
        message[7] = 0x42;
        message[21] = 6;
        message[23] = static_cast<char>(named);
        std::memcpy(message + 24, username, named);
        const int size = static_cast<int>(wire.size());
        if (send(peer, wire.data(), size, 0) != size) return false;
        for (int i = 0; i < 500 && number == 0; ++i)
            Sleep(10);
        return number != 0;
    }
};

/// One round with whoever holds the other end: "ping" out, "pong" back.
bool answersPing(SOCKET peer)
{
    char got[8];
    return send(peer, "ping", 4, 0) == 4 && readWithin(peer, got, sizeof(got), 20000) == 4 &&
           std::memcmp(got, "pong", 4) == 0;
}

/// This test started again as `arguments`, with no window and none of this
/// process's handles, and not waited for.
bool startSecondProcess(const std::wstring& arguments, PROCESS_INFORMATION* child)
{
    const std::wstring quote(1, static_cast<wchar_t>(34));
    const std::wstring command = quote + ownImage().toStdWString() + quote + L" " + arguments;
    std::vector<wchar_t> line(command.begin(), command.end());
    line.push_back(0);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    return CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                          nullptr, &startup, child) != 0;
}

/// Its exit code; 99 when it did not end in time, and is then ended.
DWORD endOf(PROCESS_INFORMATION& child)
{
    DWORD code = 99;
    if (WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0)
        GetExitCodeProcess(child.hProcess, &code);
    else
        TerminateProcess(child.hProcess, 98);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return code;
}

/// The two ways a connection the server took reaches a worker on Windows, for
/// real: between this process, which holds it as the server does, and a
/// second one, which gets it as a worker does and answers on it.
void theConnectionsAcrossProcesses()
{
    const auto still = [](uintptr_t, const uint8_t*, size_t) { return true; };

    SECTION("IceMuxHandles: a connection described for a second process, which answers on it");
    {
        KeptForAnAgent kept;
        CHECK(kept.make(1, 11));
        // Where the description will be: it can only be made once the second
        // process exists, which waits for it there
        wchar_t folder[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, folder);
        const std::wstring file = std::wstring(folder) + L"mw-tnr-" +
                                  std::to_wstring(GetCurrentProcessId()) + L"-" +
                                  std::to_wstring(GetTickCount64()) + L".hex";
        PROCESS_INFORMATION child{};
        const bool started =
            kept.number != 0 && startSecondProcess(L"--takes-connection described " +
                                                       std::to_wstring(kept.port) + L" " + file,
                                                   &child);
        CHECK(started);
        if (started) {
            // Described for that process, by a handle held on it, as the
            // server does for a worker it started
            void* held = IceMuxTcp::holdProcess(child.dwProcessId);
            std::vector<uint8_t> description, frame;
            CHECK(kept.tcp.describeFor(1, kept.number, held, &description, &frame));
            IceMuxTcp::letGoOfProcess(held);
            std::string hex;
            for (const uint8_t byte : description) {
                char two[3] = {};
                std::snprintf(two, sizeof(two), "%02x", static_cast<unsigned>(byte));
                hex += two;
            }
            // Whole under another name first: the second process never
            // reads part of it
            const std::wstring part = file + L".part";
            const HANDLE out = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                           FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(out != INVALID_HANDLE_VALUE);
            if (out != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                CHECK(WriteFile(out, hex.data(), static_cast<DWORD>(hex.size()), &written,
                                nullptr) != 0);
                CloseHandle(out);
                CHECK(MoveFileW(part.c_str(), file.c_str()) != 0);
            }
            // The second process has its own end, and answers on it
            CHECK(answersPing(kept.peer));
            // It says so: this process lets go of its end, and the connection
            // lives on in the other
            kept.tcp.answered(11, kept.number);
            Sleep(300);
            CHECK(!kept.tcp.use(1, kept.number, still));
            CHECK(answersPing(kept.peer));
            CHECK(endOf(child) == 0);
            DeleteFileW(file.c_str());
        }
    }

    SECTION("IceMuxHandles: a connection named to a second process, which copies it out");
    {
        KeptForAnAgent kept;
        CHECK(kept.make(2, 12));
        uint64_t handle = 0;
        std::vector<uint8_t> frame;
        uint16_t local = 0, remote = 0;
        const bool named =
            kept.number != 0 && kept.tcp.nameFor(2, kept.number, &handle, &frame, &local, &remote);
        CHECK(named);
        const auto copying = [&](uint16_t saidRemote) {
            return L"--takes-connection copied " + std::to_wstring(GetCurrentProcessId()) + L" " +
                   std::to_wstring(handle) + L" " + std::to_wstring(kept.port) + L" " +
                   std::to_wstring(local) + L" " + std::to_wstring(saidRemote);
        };
        if (named) {
            // Told other ports than the connection's: it copies, finds the
            // copy is not what was named, closes it and says so. The server's
            // own end is as it was.
            PROCESS_INFORMATION wrong{};
            const bool refused =
                startSecondProcess(copying(static_cast<uint16_t>(remote + 1)), &wrong);
            CHECK(refused);
            if (refused) CHECK(endOf(wrong) == 6);
            CHECK(kept.tcp.use(2, kept.number, still));

            // Told the connection's own: it has it, and answers on it
            PROCESS_INFORMATION child{};
            const bool started = startSecondProcess(copying(remote), &child);
            CHECK(started);
            if (started) {
                CHECK(answersPing(kept.peer));
                // Named, the connection waited for that process's word and
                // for nothing else: now this one lets go, and it lives on
                kept.tcp.answered(12, kept.number);
                Sleep(300);
                CHECK(!kept.tcp.use(2, kept.number, still));
                CHECK(answersPing(kept.peer));
                CHECK(endOf(child) == 0);
            }
        }
    }
}

} // namespace

/// The second process of the test below: `run_tests --adopt-socket <pid>
/// <handle> <port> <dest>`. It takes the socket out of the first, as a worker
/// does out of its server, and sends one datagram through it. 0 when it did.
int run_ice_mux_adopt_child(int argc, char** argv)
{
    if (argc != 6) return 2;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 3;
    const auto pid = static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10));
    const uint64_t handle = std::strtoull(argv[3], nullptr, 10);
    const auto port = static_cast<uint16_t>(std::strtoul(argv[4], nullptr, 10));
    const auto dest = static_cast<uint16_t>(std::strtoul(argv[5], nullptr, 10));
    QString why;
    const std::vector<uintptr_t> got = adopt(pid, {Wanted{handle, port}}, isThisTest, &why);
    if (got.size() != 1) {
        std::fprintf(stderr, "  (child: %s)\n", why.toUtf8().constData());
        return 4;
    }
    const sockaddr_in to = loopback(dest);
    const int sent = sendto(static_cast<SOCKET>(got[0]), "taken", 5, 0,
                            reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    closesocket(static_cast<SOCKET>(got[0]));
    return sent == 5 ? 0 : 5;
}

/// The second process of theConnectionsAcrossProcesses(): `run_tests
/// --takes-connection described <port> <file>` or `... copied <pid> <handle>
/// <port> <local> <remote>`. It gets one TCP connection as a worker gets it,
/// from the description the first made for it or by copying it out of the
/// first, and answers "pong" to "ping" on it, twice. 0 when it did; 6 when
/// what it copied is not the connection it was told of; 9 when it held a
/// socket under the first's number before it copied anything.
int run_ice_mux_connection_child(int argc, char** argv)
{
    using mw::icemuxhandles::kNoSocket;
    if (argc < 5) return 2;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 3;
    const std::string how = argv[2];
    QString why;
    uintptr_t taken = kNoSocket;
    if (how == "described" && argc == 5) {
        const auto port = static_cast<uint16_t>(std::strtoul(argv[3], nullptr, 10));
        // Written once this process exists: waited for
        std::vector<uint8_t> description;
        for (int i = 0; i < 2000 && description.empty(); ++i) {
            const HANDLE in = CreateFileA(argv[4], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (in == INVALID_HANDLE_VALUE) {
                Sleep(10);
                continue;
            }
            char hex[4096] = {};
            DWORD got = 0;
            ReadFile(in, hex, sizeof(hex), &got, nullptr);
            CloseHandle(in);
            for (DWORD at = 0; at + 1 < got; at += 2) {
                const char two[3] = {hex[at], hex[at + 1], 0};
                description.push_back(static_cast<uint8_t>(std::strtoul(two, nullptr, 16)));
            }
        }
        taken = mw::icemuxhandles::openConnection(description, {port}, &why);
    } else if (how == "copied" && argc == 8) {
        const auto pid = static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10));
        const uint64_t handle = std::strtoull(argv[4], nullptr, 10);
        const auto port = static_cast<uint16_t>(std::strtoul(argv[5], nullptr, 10));
        const auto local = static_cast<uint16_t>(std::strtoul(argv[6], nullptr, 10));
        const auto remote = static_cast<uint16_t>(std::strtoul(argv[7], nullptr, 10));
        // Started with none of the first's handles: the number it was told
        // names no socket in this process, until it has copied one
        int type = 0;
        int typeLength = sizeof(type);
        if (getsockopt(static_cast<SOCKET>(handle), SOL_SOCKET, SO_TYPE,
                       reinterpret_cast<char*>(&type), &typeLength) == 0)
            return 9;
        const auto server = mw::icemuxhandles::Server::open(pid, isThisTest, &why);
        if (!server) {
            std::fprintf(stderr, "  (child: %s)%c", why.toUtf8().constData(), 10);
            return 4;
        }
        server->windowOpened();
        taken = server->copyConnection(handle, {port}, &why);
        // Held against the two ports it was told, as a worker does
        uint16_t here = 0, there = 0;
        if (taken != kNoSocket && (!mw::icemuxhandles::connectionPorts(taken, &here, &there) ||
                                   here != local || there != remote)) {
            closesocket(static_cast<SOCKET>(taken));
            return 6;
        }
    } else {
        return 2;
    }
    if (taken == kNoSocket) {
        std::fprintf(stderr, "  (child: %s)%c", why.toUtf8().constData(), 10);
        return 5;
    }
    const SOCKET s = static_cast<SOCKET>(taken);
    for (int round = 0; round < 2; ++round) {
        char got[8];
        if (readWithin(s, got, sizeof(got), 30000) != 4 || std::memcmp(got, "ping", 4) != 0)
            return 7;
        if (send(s, "pong", 4, 0) != 4) return 8;
    }
    closesocket(s);
    return 0;
}

/// Another second process: `run_tests --inherited-socket <handle> <port>`,
/// started with whatever of the first can be inherited. 7 when the handle is,
/// in this process, a UDP socket bound to that port; 0 when it is not.
int run_ice_mux_inherit_child(int argc, char** argv)
{
    if (argc != 4) return 2;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 3;
    const auto s = static_cast<SOCKET>(std::strtoull(argv[2], nullptr, 10));
    const auto port = static_cast<uint16_t>(std::strtoul(argv[3], nullptr, 10));
    sockaddr_storage bound{};
    int boundLen = sizeof(bound);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&bound), &boundLen) != 0) return 0;
    uint16_t boundPort = 0;
    if (bound.ss_family == AF_INET6)
        boundPort = ntohs(reinterpret_cast<const sockaddr_in6*>(&bound)->sin6_port);
    else if (bound.ss_family == AF_INET)
        boundPort = ntohs(reinterpret_cast<const sockaddr_in*>(&bound)->sin_port);
    return boundPort == port ? 7 : 0;
}

int run_ice_mux_started_child(int, char**)
{
    return 2;
}

int run_ice_mux_holds_child(int, char**)
{
    return 2;
}

void run_ice_mux_handles_tests()
{
    whoGetsTheSockets();
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    theFeed();
    theConnections();
    theConnectionsTaken();
    theConnectionsAcrossProcesses();
    const uint32_t self = GetCurrentProcessId();
    QString why;
    // Descriptors left open across a start are another system's way
    CHECK(mw::icemuxhandles::inherited({{3, 48550}}, &why).empty());
    CHECK(!why.isEmpty());
    SECTION("IceMuxHandles: a socket copied out of the server is checked before it is used");

    uint16_t sharedPort = 0, otherPort = 0, sinkPort = 0, tcpPort = 0;
    const SOCKET shared = boundSocket(SOCK_DGRAM, &sharedPort);
    const SOCKET other = boundSocket(SOCK_DGRAM, &otherPort);
    const SOCKET sink = boundSocket(SOCK_DGRAM, &sinkPort);
    const SOCKET tcp = boundSocket(SOCK_STREAM, &tcpPort);
    const auto number = [](SOCKET s) { return static_cast<uint64_t>(s); };
    char got[64];
    const int room = static_cast<int>(sizeof(got));

    // Two sockets, in the order asked: copies, not the handles themselves
    std::vector<uintptr_t> copies =
        adopt(self, {{number(shared), sharedPort}, {number(other), otherPort}}, isThisTest, &why);
    CHECK(copies.size() == 2);
    if (copies.size() == 2) {
        CHECK(copies[0] != static_cast<uintptr_t>(shared));
        CHECK(copies[0] != copies[1]);
        // A copy is this process's alone: nothing it starts gets it
        CHECK(!inherited(copies[0]) && !inherited(copies[1]));
        // What is sent through a copy leaves from the shared port
        const sockaddr_in to = loopback(sinkPort);
        CHECK(sendto(static_cast<SOCKET>(copies[0]), "hello", 5, 0,
                     reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 5);
        sockaddr_in from{};
        int fromLen = sizeof(from);
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(sink, &readable);
        timeval wait{2, 0};
        CHECK(select(0, &readable, nullptr, nullptr, &wait) == 1);
        CHECK(recvfrom(sink, got, room, 0, reinterpret_cast<sockaddr*>(&from), &fromLen) == 5);
        CHECK(ntohs(from.sin_port) == sharedPort);
        // Closing the copies leaves the server's own sockets as they were
        closesocket(static_cast<SOCKET>(copies[0]));
        closesocket(static_cast<SOCKET>(copies[1]));
        CHECK(sendto(shared, "again", 5, 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) ==
              5);
        CHECK(readWithin(sink, got, room, 2000) == 5);
    }

    SECTION("IceMuxHandles: anything else is closed, and nothing is kept of the lot");
    // Not the port that was said
    why.clear();
    CHECK(adopt(self, {{number(shared), otherPort}}, isThisTest, &why).empty());
    CHECK(!why.isEmpty());
    // A socket of another kind
    CHECK(adopt(self, {{number(tcp), tcpPort}}, isThisTest, &why).empty());
    // A handle that is no socket at all: its copy is closed, the handle is not
    const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(adopt(self, {{static_cast<uint64_t>(reinterpret_cast<uintptr_t>(event)), sharedPort}},
                isThisTest, &why)
              .empty());
    CHECK(handleOpen(event));
    CHECK(SetEvent(event) != 0);
    // A number that is no handle
    CHECK(adopt(self, {{0xFFFFFFF0ull, sharedPort}}, isThisTest, &why).empty());
    // One good and one bad: none is kept, and the good one's copy is closed
    // (the server's own stays usable)
    CHECK(adopt(self, {{number(shared), sharedPort}, {number(tcp), tcpPort}}, isThisTest, &why)
              .empty());
    {
        const sockaddr_in to = loopback(sinkPort);
        CHECK(sendto(shared, "still", 5, 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) ==
              5);
        CHECK(readWithin(sink, got, room, 2000) == 5);
    }
    // None, too many, or one without a number
    CHECK(adopt(self, {}, isThisTest, &why).empty());
    CHECK(adopt(self,
                std::vector<Wanted>(mw::icemuxhandles::kMax + 1, {number(shared), sharedPort}),
                isThisTest, &why)
              .empty());
    CHECK(adopt(self, {{0, sharedPort}}, isThisTest, &why).empty());
    CHECK(adopt(self, {{number(shared), 0}}, isThisTest, &why).empty());

    SECTION("IceMuxHandles: only from the server, and never from above it");
    // No server (a worker that has no pipes to one), or no way to know it
    CHECK(adopt(0, {{number(shared), sharedPort}}, isThisTest, &why).empty());
    CHECK(adopt(self, {{number(shared), sharedPort}}, nullptr, &why).empty());
    // A process that is not the server, whatever it holds
    why.clear();
    CHECK(adopt(
              self, {{number(shared), sharedPort}}, [](const QString&) { return false; }, &why)
              .empty());
    CHECK(why.contains(QStringLiteral("not the server")));
    // The image the check is given is the opened process's own
    QString seen;
    copies = adopt(
        self, {{number(shared), sharedPort}},
        [&seen](const QString& image) {
            seen = image;
            return true;
        },
        &why);
    CHECK(copies.size() == 1);
    CHECK(seen.compare(ownImage(), Qt::CaseInsensitive) == 0);
    for (const uintptr_t s : copies)
        closesocket(static_cast<SOCKET>(s));
    // A process that is gone
    CHECK(adopt(0x7FFFFFF0u, {{number(shared), sharedPort}}, isThisTest, &why).empty());

    SECTION("IceMuxHandles: the mux's own sockets, by the numbers it gives a worker above it");
    {
        using namespace mw::routerports;
        IceMux mux;
        std::string reason;
        CHECK(mux.start(&reason));
        // Two ports of the stream block nobody has, from its far end
        std::vector<uint16_t> held;
        for (int p = kMediaBasePort + kMediaPortCount - 1; p >= kMediaBasePort && held.size() < 2;
             --p)
            if (mux.hold(static_cast<uint16_t>(p)) == IceMux::Held::NewlyBound)
                held.push_back(static_cast<uint16_t>(p));
        CHECK(held.size() == 2);
        if (held.size() == 2) {
            CHECK(mux.serve(IceMux::kStandard, held[0]));
            CHECK(mux.serve(IceMux::kBlock, held[1]));
            const IceMux::Share share = mux.shareByHandle();
            CHECK(share.sockets == mux.serving());
            CHECK(share.ports == held);
            CHECK(share.handles.size() == 2 && share.descriptions.empty());
            std::vector<Wanted> wanted;
            for (size_t i = 0; i < share.handles.size(); ++i)
                wanted.push_back({share.handles[i], share.ports[i]});
            // Sockets of IPv4 and IPv6 at once: each is known by its port all the same
            const std::vector<uintptr_t> taken = adopt(self, wanted, isThisTest, &why);
            CHECK(taken.size() == 2);
            for (const uintptr_t s : taken)
                closesocket(static_cast<SOCKET>(s));
            // Each copy must be the socket of its own port: the ports the
            // other way round are refused
            std::swap(wanted[0].port, wanted[1].port);
            CHECK(adopt(self, wanted, isThisTest, &why).empty());
            // Handed instead: described for one process, no number given
            const IceMux::Share described = mux.shareWith(self, &reason);
            CHECK(described.sockets == share.sockets && described.ports == held);
            CHECK(described.descriptions.size() == 2 && described.handles.empty());
            // The process it was described for opens each, checked like a
            // copy and its own alone like one
            for (size_t i = 0; i < described.descriptions.size(); ++i) {
                const uintptr_t opened =
                    mw::icemuxhandles::open(described.descriptions[i], held[i], &why);
                CHECK(opened != kNoSocket);
                if (opened == kNoSocket) continue;
                CHECK(!inherited(opened));
                closesocket(static_cast<SOCKET>(opened));
            }
            // Not the port that was said, or no description at all
            why.clear();
            CHECK(mw::icemuxhandles::open(described.descriptions[0], held[1], &why) == kNoSocket);
            CHECK(!why.isEmpty());
            CHECK(mw::icemuxhandles::open(described.descriptions[0], 0, &why) == kNoSocket);
            std::vector<uint8_t> cut = described.descriptions[0];
            cut.pop_back();
            CHECK(mw::icemuxhandles::open(cut, held[0], &why) == kNoSocket);
            CHECK(mw::icemuxhandles::open({}, held[0], &why) == kNoSocket);
            mux.release(described.lease);

            // The mux's own sockets go to no process for being started by
            // this one. A socket made the plain way does: that is what the
            // second process can see, and what it does not see of the mux's.
            for (const uint64_t handle : share.handles)
                CHECK(!inherited(static_cast<uintptr_t>(handle)));
            CHECK(inherited(static_cast<uintptr_t>(shared)));
            const auto seenBy = [](uint64_t handle, uint16_t port) {
                return secondProcess(L"--inherited-socket " + std::to_wstring(handle) + L" " +
                                         std::to_wstring(port),
                                     true);
            };
            CHECK(seenBy(number(shared), sharedPort) == 7);
            CHECK(seenBy(share.handles[0], share.ports[0]) == 0);
            CHECK(seenBy(share.handles[1], share.ports[1]) == 0);
            mux.release(share.lease);
            // The mux reads on: taking a copy and closing it took nothing from it
            CHECK(mux.healthy() && mux.holds(held[0]) && mux.holds(held[1]));
        }
        mux.stop();
    }

    SECTION("IceMuxHandles: taken by a second process, as a worker takes it from its server");
    {
        const std::wstring command = L"\"" + ownImage().toStdWString() + L"\" --adopt-socket " +
                                     std::to_wstring(self) + L" " +
                                     std::to_wstring(number(shared)) + L" " +
                                     std::to_wstring(sharedPort) + L" " + std::to_wstring(sinkPort);
        std::vector<wchar_t> line(command.begin(), command.end());
        line.push_back(L'\0');
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        // No window, and none of this process's handles: the child has only
        // what it copies out
        const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child);
        CHECK(started != 0);
        if (started) {
            sockaddr_in from{};
            int fromLen = sizeof(from);
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(sink, &readable);
            timeval wait{20, 0};
            const int ready = select(0, &readable, nullptr, nullptr, &wait);
            CHECK(ready == 1);
            if (ready == 1) {
                const int n =
                    recvfrom(sink, got, room, 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
                CHECK(n == 5 && std::memcmp(got, "taken", 5) == 0);
                // Sent from the shared port, by the other process
                CHECK(ntohs(from.sin_port) == sharedPort);
            }
            CHECK(WaitForSingleObject(child.hProcess, 20000) == WAIT_OBJECT_0);
            DWORD code = 99;
            GetExitCodeProcess(child.hProcess, &code);
            CHECK(code == 0);
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
        }
    }

    CloseHandle(event);
    closesocket(shared);
    closesocket(other);
    closesocket(sink);
    closesocket(tcp);
}

#else

int run_ice_mux_adopt_child(int, char**)
{
    return 2;
}

int run_ice_mux_connection_child(int, char**)
{
    return 2;
}

int run_ice_mux_inherit_child(int, char**)
{
    return 2;
}

namespace {

bool isOpen(int fd)
{
    return fcntl(fd, F_GETFD) != -1;
}

/// Whether nothing this process starts gets `fd`.
bool keptHere(int fd)
{
    const int flags = fcntl(fd, F_GETFD);
    return flags != -1 && (flags & FD_CLOEXEC) != 0;
}

/// Whether `fd` is, in this process, a UDP socket bound to `port`.
bool holdsUdpOn(int fd, uint16_t port)
{
    int type = 0;
    socklen_t typeLength = sizeof(type);
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &typeLength) != 0 || type != SOCK_DGRAM)
        return false;
    sockaddr_storage bound{};
    socklen_t length = sizeof(bound);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &length) != 0) return false;
    if (bound.ss_family == AF_INET6)
        return ntohs(reinterpret_cast<const sockaddr_in6*>(&bound)->sin6_port) == port;
    if (bound.ss_family == AF_INET)
        return ntohs(reinterpret_cast<const sockaddr_in*>(&bound)->sin_port) == port;
    return false;
}

#ifdef __linux__
/// The package's launcher as the tests build it, next to this runner and
/// made to start it (tests/CMakeLists.txt): empty when it cannot be found.
std::string launcherOfThisRunner()
{
    char self[4096];
    const ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (length <= 0) return {};
    self[length] = '\0';
    const std::string launcher = std::string(self) + "-launch";
    return access(launcher.c_str(), X_OK) == 0 ? launcher : std::string();
}

/// This test, started again as `arguments`, the way a server starts a worker:
/// the descriptors in `handed` are left open across the start, and no other.
/// `through`: the program started, which starts this test in turn (the
/// package's launcher), this test itself when empty. Its exit code, 99 when
/// it did not run.
int startedAgain(const std::vector<std::string>& arguments, const std::vector<int>& handed,
                 const std::string& through = {})
{
    char self[4096];
    const ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (length <= 0) return 99;
    self[length] = '\0';
    const char* program = through.empty() ? self : through.c_str();
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program));
    for (const std::string& argument : arguments)
        argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    const pid_t child = fork();
    if (child < 0) return 99;
    if (child == 0) {
        mw::icemuxhandles::leaveOpenAcrossExec(handed.data(), handed.size());
        execv(program, argv.data());
        _exit(98);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status)) return 99;
    return WEXITSTATUS(status);
}
#endif

} // namespace

/// A second process: `run_tests --holds-socket <descriptor> <port>`. 7 when
/// that number is, in it, a UDP socket bound to that port; 0 when it is not.
int run_ice_mux_holds_child(int argc, char** argv)
{
    if (argc != 4) return 2;
    const int fd = static_cast<int>(std::strtol(argv[2], nullptr, 10));
    const auto port = static_cast<uint16_t>(std::strtoul(argv[3], nullptr, 10));
    return holdsUdpOn(fd, port) ? 7 : 0;
}

/// Another: `run_tests --started-with-sockets <dest> <descriptor> <port> …`,
/// a worker as its server starts it. It takes the sockets it was started
/// with, sends one datagram through the first, and starts a process of its
/// own, which must hold none of them. 0 when all of that is so.
int run_ice_mux_started_child(int argc, char** argv)
{
    if (argc < 5 || (argc - 3) % 2 != 0) return 2;
    const auto dest = static_cast<uint16_t>(std::strtoul(argv[2], nullptr, 10));
    std::vector<mw::icemuxhandles::Wanted> told;
    for (int i = 3; i + 1 < argc; i += 2)
        told.push_back({std::strtoull(argv[i], nullptr, 10),
                        static_cast<uint16_t>(std::strtoul(argv[i + 1], nullptr, 10))});
    QString why;
    const std::vector<uintptr_t> got = mw::icemuxhandles::inherited(told, &why);
    if (got.size() != told.size()) {
        std::fprintf(stderr, "  (child: %s)\n", why.toUtf8().constData());
        return 4;
    }
    if (!sendThree(static_cast<int>(got[0]), dest, "tak")) return 5;
#ifdef __linux__
    // What this process starts gets none of them
    for (const mw::icemuxhandles::Wanted& w : told)
        if (startedAgain({"--holds-socket", std::to_string(w.handle), std::to_string(w.port)},
                         {}) != 0)
            return 6;
#endif
    return 0;
}

void run_ice_mux_handles_tests()
{
    using mw::icemuxhandles::inherited;
    using mw::icemuxhandles::Wanted;
    whoGetsTheSockets();
    theFeed();
    theConnections();
    SECTION("IceMuxHandles: nothing is taken out of a server, or opened from a description");
    QString why;
    CHECK(mw::icemuxhandles::adopt(1, {{1, 1}}, [](const QString&) { return true; }, &why).empty());
    CHECK(!why.isEmpty());
    why.clear();
    CHECK(mw::icemuxhandles::open({1, 2, 3}, 1, &why) == mw::icemuxhandles::kNoSocket);
    CHECK(!why.isEmpty());

    SECTION("IceMuxHandles: the sockets a worker was started with");
    const auto number = [](int fd) { return static_cast<uint64_t>(fd); };
    uint16_t sinkPort = 0;
    const int sink = plainUdp(&sinkPort);
    {
        // Left open across the start: as the worker finds them, they would
        // go on to whatever it starts
        uint16_t firstPort = 0, secondPort = 0;
        const int first = plainUdp(&firstPort);
        const int second = plainUdp(&secondPort);
        CHECK(!keptHere(first) && !keptHere(second));
        why.clear();
        const std::vector<uintptr_t> got =
            inherited({{number(first), firstPort}, {number(second), secondPort}}, &why);
        // In the order told, the very descriptors, and kept from what it starts
        CHECK(got == (std::vector<uintptr_t>{static_cast<uintptr_t>(first),
                                             static_cast<uintptr_t>(second)}));
        CHECK(why.isEmpty());
        CHECK(keptHere(first) && keptHere(second));
        // What is sent through one leaves from the shared port
        uint16_t from = 0;
        CHECK(sendThree(first, sinkPort, "one"));
        CHECK(firstByteWithin(sink, 2000, &from) == 'o');
        CHECK(from == firstPort);
        close(first);
        close(second);
    }

    SECTION("IceMuxHandles: anything else is refused, and only what was handed is closed");
    {
        // The second is not the socket of the port said: nothing is kept. The
        // first was what the server said, handed for this, and is closed; the
        // second is left, kept from what this process starts.
        uint16_t firstPort = 0, secondPort = 0;
        const int first = plainUdp(&firstPort);
        const int second = plainUdp(&secondPort);
        why.clear();
        CHECK(inherited({{number(first), firstPort}, {number(second), firstPort}}, &why).empty());
        CHECK(!why.isEmpty());
        CHECK(!isOpen(first));
        CHECK(isOpen(second) && keptHere(second));
        close(second);
    }
    {
        // The first is not: the second is looked at all the same, and closed
        uint16_t firstPort = 0, secondPort = 0;
        const int first = plainUdp(&firstPort);
        const int second = plainUdp(&secondPort);
        CHECK(inherited({{number(first), secondPort}, {number(second), secondPort}}, &why).empty());
        CHECK(isOpen(first) && keptHere(first));
        CHECK(!isOpen(second));
        close(first);
    }
    {
        // The second of three is not: the first and the third were handed,
        // and neither stays open here to keep its port from the server
        uint16_t ports[3] = {0, 0, 0};
        const int a = plainUdp(&ports[0]);
        const int b = plainUdp(&ports[1]);
        const int c = plainUdp(&ports[2]);
        why.clear();
        CHECK(inherited({{number(a), ports[0]}, {number(b), ports[0]}, {number(c), ports[2]}}, &why)
                  .empty());
        CHECK(!why.isEmpty());
        CHECK(!isOpen(a) && !isOpen(c));
        CHECK(isOpen(b) && keptHere(b));
        close(b);
    }
    {
        // None of them is: nothing is closed
        uint16_t firstPort = 0, secondPort = 0;
        const int first = plainUdp(&firstPort);
        const int second = plainUdp(&secondPort);
        CHECK(inherited({{number(first), secondPort}, {number(second), firstPort}}, &why).empty());
        CHECK(isOpen(first) && isOpen(second));
        CHECK(keptHere(first) && keptHere(second));
        close(first);
        close(second);
    }
    {
        // A socket of another kind, on the very port said
        const int tcp = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(a);
        CHECK(bind(tcp, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) == 0);
        CHECK(getsockname(tcp, reinterpret_cast<sockaddr*>(&a), &length) == 0);
        CHECK(inherited({{number(tcp), ntohs(a.sin_port)}}, &why).empty());
        CHECK(isOpen(tcp) && keptHere(tcp));
        close(tcp);
    }
    {
        // A descriptor that is no socket: some other one of this process. It
        // is not closed, and still works.
        int ends[2] = {-1, -1};
        CHECK(pipe(ends) == 0);
        CHECK(inherited({{number(ends[1]), 48550}}, &why).empty());
        CHECK(isOpen(ends[1]));
        CHECK(write(ends[1], "x", 1) == 1);
        close(ends[0]);
        close(ends[1]);
    }
    {
        // The standard three are never a handed socket, and are not touched
        int before[3];
        for (int fd = 0; fd < 3; ++fd)
            before[fd] = fcntl(fd, F_GETFD);
        for (int fd = 0; fd < 3; ++fd)
            CHECK(inherited({{number(fd), 48550}}, &why).empty());
        for (int fd = 0; fd < 3; ++fd)
            CHECK(fcntl(fd, F_GETFD) == before[fd]);
    }
    {
        // One number for two sockets, a number out of range, no port, none,
        // too many, a number that is no descriptor at all
        uint16_t port = 0;
        const int one = plainUdp(&port);
        CHECK(inherited({{number(one), port}, {number(one), port}}, &why).empty());
        CHECK(isOpen(one) && keptHere(one));
        CHECK(inherited({{uint64_t(1) << 40, port}}, &why).empty());
        CHECK(inherited({{number(one), 0}}, &why).empty());
        CHECK(inherited({}, &why).empty());
        std::vector<Wanted> many;
        std::vector<int> made;
        for (size_t i = 0; i <= mw::icemuxhandles::kMax; ++i) {
            uint16_t p = 0;
            made.push_back(plainUdp(&p));
            many.push_back({number(made.back()), p});
        }
        CHECK(inherited(many, &why).empty());
        for (const int fd : made) {
            CHECK(isOpen(fd) && keptHere(fd));
            close(fd);
        }
        CHECK(isOpen(one));
        close(one);
        CHECK(inherited({{number(one), port}}, &why).empty());
    }

#ifdef __linux__
    SECTION("IceMuxHandles: the mux's sockets cross one start, the worker's, and no other");
    {
        using namespace mw::routerports;
        IceMux mux;
        std::string reason;
        CHECK(mux.start(&reason));
        // Two ports of the stream block nobody has, from its far end
        std::vector<uint16_t> held;
        for (int p = kMediaBasePort + kMediaPortCount - 1; p >= kMediaBasePort && held.size() < 2;
             --p)
            if (mux.hold(static_cast<uint16_t>(p)) == IceMux::Held::NewlyBound)
                held.push_back(static_cast<uint16_t>(p));
        CHECK(held.size() == 2);
        if (held.size() == 2) {
            CHECK(mux.serve(IceMux::kStandard, held[0]));
            CHECK(mux.serve(IceMux::kBlock, held[1]));
            // What a worker is given: this process's own descriptors, by number
            const IceMux::Share share = mux.shareByHandle();
            CHECK(share.handles.size() == 2 && share.ports == held);
            std::vector<int> fds;
            for (const uint64_t handle : share.handles)
                fds.push_back(static_cast<int>(handle));
            const auto text = [](uint64_t n) { return std::to_string(n); };
            for (const int fd : fds)
                CHECK(keptHere(fd));

            // A process started without the hand-over holds neither
            for (size_t i = 0; i < fds.size(); ++i)
                CHECK(startedAgain({"--holds-socket", text(share.handles[i]), text(held[i])}, {}) ==
                      0);
            // Started with it, it does: that is what the answer above is worth
            CHECK(startedAgain({"--holds-socket", text(share.handles[0]), text(held[0])}, fds) ==
                  7);
            // …and only what it was handed
            CHECK(startedAgain({"--holds-socket", text(share.handles[1]), text(held[1])},
                               {fds[0]}) == 0);

            // A worker: it takes both, sends from the first shared port, and
            // what it starts in turn holds none
            CHECK(startedAgain({"--started-with-sockets", text(sinkPort), text(share.handles[0]),
                                text(held[0]), text(share.handles[1]), text(held[1])},
                               fds) == 0);
            uint16_t from = 0;
            CHECK(firstByteWithin(sink, 5000, &from) == 't');
            CHECK(from == held[0]);
            // Told the ports the other way round, it takes none
            CHECK(startedAgain({"--started-with-sockets", text(sinkPort), text(share.handles[0]),
                                text(held[1]), text(share.handles[1]), text(held[0])},
                               fds) == 4);

            // Through the package's launcher, which is how a native worker is
            // started: the same. Run as root the launcher hands its
            // capability over and starts the worker from a known environment;
            // run as anyone else it starts it as it was asked. Either way
            // what was left open reaches the worker, and nothing else does.
            const std::string launcher = launcherOfThisRunner();
            CHECK(!launcher.empty());
            if (!launcher.empty()) {
                CHECK(startedAgain({"--holds-socket", text(share.handles[0]), text(held[0])}, {},
                                   launcher) == 0);
                CHECK(startedAgain({"--holds-socket", text(share.handles[0]), text(held[0])}, fds,
                                   launcher) == 7);
                // …in the mode it starts a worker in
                CHECK(startedAgain({"--stream-worker", "--holds-socket", text(share.handles[1]),
                                    text(held[1])},
                                   {}, launcher) == 0);
                CHECK(startedAgain({"--stream-worker", "--holds-socket", text(share.handles[1]),
                                    text(held[1])},
                                   {fds[1]}, launcher) == 7);
                CHECK(startedAgain({"--stream-worker", "--started-with-sockets", text(sinkPort),
                                    text(share.handles[0]), text(held[0]), text(share.handles[1]),
                                    text(held[1])},
                                   fds, launcher) == 0);
                from = 0;
                CHECK(firstByteWithin(sink, 5000, &from) == 't');
                CHECK(from == held[0]);
            }

            // The server's own are as they were: kept from every other start,
            // and the mux reads on
            for (const int fd : fds)
                CHECK(keptHere(fd));
            CHECK(mux.healthy() && mux.holds(held[0]) && mux.holds(held[1]));
            mux.release(share.lease);
        }
        mux.stop();
    }
#endif
    close(sink);
}

#endif
