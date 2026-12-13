// PS5Droid - Linux socket ABI tests (host-side, real host sockets).
#include "test_framework.h"

#include <cstring>
#include <string>

#include <unistd.h>

#include "compat/linux_abi.h"
#include "compat/memory_compat.h"
#include "compat/net_compat.h"
#include "compat/syscall_dispatch.h"

using namespace ps5droid::compat;
using namespace ps5droid::linux_abi;

namespace {

std::string unique_path(const char* tag) {
    return "/tmp/ps5droid_" + std::string(tag) + "_" + std::to_string(::getpid()) + ".sock";
}

uint32_t make_unix_addr(net::LinuxSockaddrUn* addr, const std::string& path) {
    std::memset(addr, 0, sizeof(*addr));
    addr->family = net::kAfUnix;
    std::memcpy(addr->path, path.c_str(), path.size() + 1);
    return static_cast<uint32_t>(2 + path.size() + 1);
}

DispatchResult call(SyscallDispatch* d, int nr, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                    uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0) {
    SyscallArgs args{};
    args.a[0] = a0;
    args.a[1] = a1;
    args.a[2] = a2;
    args.a[3] = a3;
    args.a[4] = a4;
    args.a[5] = a5;
    return d->invoke(nr, args);
}

} // namespace

PS5DROID_TEST(socketpair_stream_roundtrip) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    int sv[2] = {-1, -1};
    DispatchResult r =
        call(&d, kSocketpair, net::kAfUnix, net::kSockStream, 0, reinterpret_cast<uint64_t>(sv));
    CHECK_MSG(r.ret == 0, "socketpair must succeed");
    CHECK_MSG(sv[0] >= 3 && sv[1] >= 3 && sv[0] != sv[1], "socketpair fds invalid");

    const char* msg = "binder-ready";
    r = call(&d, kWrite, static_cast<uint64_t>(sv[0]), reinterpret_cast<uint64_t>(msg),
             std::strlen(msg));
    CHECK_MSG(r.ret == static_cast<int64_t>(std::strlen(msg)), "write through socket failed");

    char buf[32] = {0};
    r = call(&d, kRead, static_cast<uint64_t>(sv[1]), reinterpret_cast<uint64_t>(buf), sizeof(buf));
    CHECK_MSG(r.ret == static_cast<int64_t>(std::strlen(msg)), "read through socket failed");
    CHECK_MSG(std::strcmp(buf, msg) == 0, "socket data mismatch");

    r = call(&d, kShutdown, static_cast<uint64_t>(sv[0]), net::kShutWr);
    CHECK_MSG(r.ret == 0, "shutdown(SHUT_WR) must succeed");
    r = call(&d, kRead, static_cast<uint64_t>(sv[1]), reinterpret_cast<uint64_t>(buf), sizeof(buf));
    CHECK_MSG(r.ret == 0, "peer must observe EOF after shutdown");

    CHECK_MSG(call(&d, kClose, static_cast<uint64_t>(sv[0])).ret == 0, "close failed");
    CHECK_MSG(call(&d, kClose, static_cast<uint64_t>(sv[1])).ret == 0, "close failed");
}

PS5DROID_TEST(unix_stream_bind_listen_connect_accept) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    std::string path = unique_path("stream");
    ::unlink(path.c_str());

    DispatchResult r = call(&d, kSocket, net::kAfUnix, net::kSockStream, 0);
    CHECK_MSG(r.ret >= 3, "socket(AF_UNIX, SOCK_STREAM) failed");
    int server = static_cast<int>(r.ret);

    net::LinuxSockaddrUn addr{};
    uint32_t addr_len = make_unix_addr(&addr, path);
    r = call(&d, kBind, static_cast<uint64_t>(server), reinterpret_cast<uint64_t>(&addr), addr_len);
    CHECK_MSG(r.ret == 0, "bind failed");
    r = call(&d, kListen, static_cast<uint64_t>(server), 4);
    CHECK_MSG(r.ret == 0, "listen failed");

    r = call(&d, kSocket, net::kAfUnix, net::kSockStream, 0);
    CHECK_MSG(r.ret >= 3, "client socket failed");
    int client = static_cast<int>(r.ret);
    r = call(&d, kConnect, static_cast<uint64_t>(client), reinterpret_cast<uint64_t>(&addr),
             addr_len);
    CHECK_MSG(r.ret == 0, "connect failed");

    net::LinuxSockaddrUn peer{};
    uint32_t peer_len = sizeof(peer);
    r = call(&d, kAccept, static_cast<uint64_t>(server), reinterpret_cast<uint64_t>(&peer),
             reinterpret_cast<uint64_t>(&peer_len));
    CHECK_MSG(r.ret >= 3, "accept failed");
    int accepted = static_cast<int>(r.ret);
    CHECK_MSG(peer.family == net::kAfUnix, "accept must report AF_UNIX");
    CHECK_MSG(peer_len >= 2, "accept must report the peer address length");

    // SO_TYPE reports the guest socket type, not the host constant.
    int type = -1;
    uint32_t type_len = sizeof(type);
    r = call(&d, kGetsockopt, static_cast<uint64_t>(accepted), net::kSolSocket, net::kSoType,
             reinterpret_cast<uint64_t>(&type), reinterpret_cast<uint64_t>(&type_len));
    CHECK_MSG(r.ret == 0 && type == net::kSockStream, "getsockopt(SO_TYPE) mismatch");

    int one = 1;
    r = call(&d, kSetsockopt, static_cast<uint64_t>(server), net::kSolSocket, net::kSoReuseaddr,
             reinterpret_cast<uint64_t>(&one), sizeof(one));
    CHECK_MSG(r.ret == 0, "setsockopt(SO_REUSEADDR) failed");

    const char* msg = "accepted";
    r = call(&d, kWrite, static_cast<uint64_t>(client), reinterpret_cast<uint64_t>(msg),
             std::strlen(msg));
    CHECK_MSG(r.ret == static_cast<int64_t>(std::strlen(msg)), "client write failed");
    char buf[32] = {0};
    r = call(&d, kRead, static_cast<uint64_t>(accepted), reinterpret_cast<uint64_t>(buf),
             sizeof(buf));
    CHECK_MSG(r.ret == static_cast<int64_t>(std::strlen(msg)), "accepted read failed");
    CHECK_MSG(std::strcmp(buf, msg) == 0, "accepted data mismatch");

    // getsockname on the server must report the bound path.
    net::LinuxSockaddrUn local{};
    uint32_t local_len = sizeof(local);
    r = call(&d, kGetsockname, static_cast<uint64_t>(server), reinterpret_cast<uint64_t>(&local),
             reinterpret_cast<uint64_t>(&local_len));
    CHECK_MSG(r.ret == 0, "getsockname failed");
    CHECK_MSG(std::string(local.path) == path, "getsockname path mismatch");

    call(&d, kClose, static_cast<uint64_t>(accepted));
    call(&d, kClose, static_cast<uint64_t>(client));
    call(&d, kClose, static_cast<uint64_t>(server));
    ::unlink(path.c_str());
}

PS5DROID_TEST(unix_dgram_sendto_recvfrom) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    std::string a_path = unique_path("dgram_a");
    std::string b_path = unique_path("dgram_b");
    ::unlink(a_path.c_str());
    ::unlink(b_path.c_str());

    DispatchResult r = call(&d, kSocket, net::kAfUnix, net::kSockDgram, 0);
    CHECK_MSG(r.ret >= 3, "datagram socket A failed");
    int a = static_cast<int>(r.ret);
    r = call(&d, kSocket, net::kAfUnix, net::kSockDgram, 0);
    CHECK_MSG(r.ret >= 3, "datagram socket B failed");
    int b = static_cast<int>(r.ret);

    net::LinuxSockaddrUn addr_a{};
    net::LinuxSockaddrUn addr_b{};
    uint32_t len_a = make_unix_addr(&addr_a, a_path);
    uint32_t len_b = make_unix_addr(&addr_b, b_path);
    CHECK_MSG(
        call(&d, kBind, static_cast<uint64_t>(a), reinterpret_cast<uint64_t>(&addr_a), len_a).ret ==
            0,
        "bind A failed");
    CHECK_MSG(
        call(&d, kBind, static_cast<uint64_t>(b), reinterpret_cast<uint64_t>(&addr_b), len_b).ret ==
            0,
        "bind B failed");

    const char* msg = "parcel";
    r = call(&d, kSendto, static_cast<uint64_t>(a), reinterpret_cast<uint64_t>(msg),
             std::strlen(msg), 0, reinterpret_cast<uint64_t>(&addr_b), len_b);
    CHECK_MSG(r.ret == static_cast<int64_t>(std::strlen(msg)), "sendto failed");

    char buf[32] = {0};
    net::LinuxSockaddrUn from{};
    uint32_t from_len = sizeof(from);
    r = call(&d, kRecvfrom, static_cast<uint64_t>(b), reinterpret_cast<uint64_t>(buf), sizeof(buf),
             0, reinterpret_cast<uint64_t>(&from), reinterpret_cast<uint64_t>(&from_len));
    CHECK_MSG(r.ret == static_cast<int64_t>(std::strlen(msg)), "recvfrom failed");
    CHECK_MSG(std::strcmp(buf, msg) == 0, "datagram data mismatch");
    CHECK_MSG(from.family == net::kAfUnix, "recvfrom source family mismatch");
    CHECK_MSG(std::string(from.path) == a_path, "recvfrom source path mismatch");

    call(&d, kClose, static_cast<uint64_t>(a));
    call(&d, kClose, static_cast<uint64_t>(b));
    ::unlink(a_path.c_str());
    ::unlink(b_path.c_str());
}

PS5DROID_TEST(sendmsg_recvmsg_gather_scatter) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    int sv[2] = {-1, -1};
    CHECK_MSG(
        call(&d, kSocketpair, net::kAfUnix, net::kSockStream, 0, reinterpret_cast<uint64_t>(sv))
                .ret == 0,
        "socketpair failed");

    char part1[] = "hello ";
    char part2[] = "world";
    net::LinuxIovec iov[2];
    iov[0].base = part1;
    iov[0].len = std::strlen(part1);
    iov[1].base = part2;
    iov[1].len = std::strlen(part2);
    net::LinuxMsghdr msg{};
    msg.iov = iov;
    msg.iovlen = 2;
    DispatchResult r =
        call(&d, kSendmsg, static_cast<uint64_t>(sv[0]), reinterpret_cast<uint64_t>(&msg), 0);
    CHECK_MSG(r.ret == 11, "sendmsg must send the summed iovec length");

    char out1[7] = {0};
    char out2[6] = {0};
    net::LinuxIovec riov[2];
    riov[0].base = out1;
    riov[0].len = 6;
    riov[1].base = out2;
    riov[1].len = 5;
    net::LinuxMsghdr rmsg{};
    rmsg.iov = riov;
    rmsg.iovlen = 2;
    r = call(&d, kRecvmsg, static_cast<uint64_t>(sv[1]), reinterpret_cast<uint64_t>(&rmsg), 0);
    CHECK_MSG(r.ret == 11, "recvmsg length mismatch");
    CHECK_MSG(std::strcmp(out1, "hello ") == 0 && std::strcmp(out2, "world") == 0,
              "scatter layout mismatch");

    // Ancillary data is explicitly unsupported rather than silently dropped.
    char ctrl[16] = {0};
    net::LinuxMsghdr cmsg{};
    cmsg.iov = riov;
    cmsg.iovlen = 1;
    cmsg.control = ctrl;
    cmsg.controllen = sizeof(ctrl);
    r = call(&d, kRecvmsg, static_cast<uint64_t>(sv[1]), reinterpret_cast<uint64_t>(&cmsg), 0);
    CHECK_MSG(r.ret == -1 && r.err == kEopnotsupp, "control buffers must return EOPNOTSUPP");

    call(&d, kClose, static_cast<uint64_t>(sv[0]));
    call(&d, kClose, static_cast<uint64_t>(sv[1]));
}

PS5DROID_TEST(socket_error_translation) {
    CompatMemory mem;
    SyscallDispatch d(&mem);

    DispatchResult r = call(&d, kSocket, 12345, net::kSockStream, 0);
    CHECK_MSG(r.ret == -1 && r.err == kEafnosupport, "unknown family must be EAFNOSUPPORT");

    r = call(&d, kSocket, net::kAfUnix, 999, 0);
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "unknown type must be EINVAL");

    r = call(&d, kSocket, net::kAfUnix, net::kSockStream, 0);
    CHECK_MSG(r.ret >= 3, "socket failed");
    int fd = static_cast<int>(r.ret);

    net::LinuxSockaddrUn addr{};
    std::string path = unique_path("missing");
    ::unlink(path.c_str());
    uint32_t len = make_unix_addr(&addr, path);
    r = call(&d, kConnect, static_cast<uint64_t>(fd), reinterpret_cast<uint64_t>(&addr), len);
    CHECK_MSG(r.ret == -1 && r.err == kEnoent, "connect to missing path must be ENOENT");

    int value = 0;
    uint32_t value_len = sizeof(value);
    r = call(&d, kGetsockopt, static_cast<uint64_t>(fd), net::kSolSocket, 9999,
             reinterpret_cast<uint64_t>(&value), reinterpret_cast<uint64_t>(&value_len));
    CHECK_MSG(r.ret == -1 && r.err == kEnoprotoopt, "unknown option must be ENOPROTOOPT");

    r = call(&d, kShutdown, static_cast<uint64_t>(fd), 7);
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "invalid shutdown how must be EINVAL");

    // Socket-only operations on a pipe report ENOTSOCK, not success.
    int pfd[2] = {-1, -1};
    CHECK_MSG(call(&d, kPipe2, reinterpret_cast<uint64_t>(pfd), 0).ret == 0, "pipe2 failed");
    r = call(&d, kGetsockname, static_cast<uint64_t>(pfd[0]), reinterpret_cast<uint64_t>(&addr),
             reinterpret_cast<uint64_t>(&len));
    CHECK_MSG(r.ret == -1 && r.err == kEnotsock, "pipe getsockname must be ENOTSOCK");

    call(&d, kClose, static_cast<uint64_t>(fd));
    call(&d, kClose, static_cast<uint64_t>(pfd[0]));
    call(&d, kClose, static_cast<uint64_t>(pfd[1]));
}

PS5DROID_TEST(socket_poll_and_epoll_readiness) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    int sv[2] = {-1, -1};
    CHECK_MSG(
        call(&d, kSocketpair, net::kAfUnix, net::kSockStream, 0, reinterpret_cast<uint64_t>(sv))
                .ret == 0,
        "socketpair failed");

    PollFd p{};
    p.fd = sv[1];
    p.events = static_cast<int16_t>(kPollIn);
    DispatchResult r = call(&d, kPoll, reinterpret_cast<uint64_t>(&p), 1, 0);
    CHECK_MSG(r.ret == 0 && p.revents == 0, "empty socket must not be readable");

    const char* msg = "x";
    CHECK_MSG(
        call(&d, kWrite, static_cast<uint64_t>(sv[0]), reinterpret_cast<uint64_t>(msg), 1).ret == 1,
        "write failed");
    r = call(&d, kPoll, reinterpret_cast<uint64_t>(&p), 1, 0);
    CHECK_MSG(r.ret == 1 && (p.revents & kPollIn) != 0, "socket must become readable");

    r = call(&d, kEpollCreate1, 0);
    CHECK_MSG(r.ret >= 3, "epoll_create1 failed");
    int epfd = static_cast<int>(r.ret);
    EpollEvent ev{};
    ev.events = kEpollIn;
    ev.data = 0x1234;
    r = call(&d, kEpollCtl, static_cast<uint64_t>(epfd), kEpollCtlAdd, static_cast<uint64_t>(sv[1]),
             reinterpret_cast<uint64_t>(&ev));
    CHECK_MSG(r.ret == 0, "epoll_ctl ADD failed");

    EpollEvent out[2] = {};
    r = call(&d, kEpollWait, static_cast<uint64_t>(epfd), reinterpret_cast<uint64_t>(out), 2, 1000);
    CHECK_MSG(r.ret == 1, "epoll_wait must report the ready socket");
    CHECK_MSG(out[0].data == 0x1234 && (out[0].events & kEpollIn) != 0,
              "epoll event payload mismatch");

    call(&d, kClose, static_cast<uint64_t>(epfd));
    call(&d, kClose, static_cast<uint64_t>(sv[0]));
    call(&d, kClose, static_cast<uint64_t>(sv[1]));
}

PS5DROID_TEST(socket_nonblocking_accept_and_fionread) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    std::string path = unique_path("nonblock");
    ::unlink(path.c_str());

    DispatchResult r = call(&d, kSocket, net::kAfUnix, net::kSockStream | net::kSockNonblock, 0);
    CHECK_MSG(r.ret >= 3, "nonblocking socket failed");
    int server = static_cast<int>(r.ret);
    net::LinuxSockaddrUn addr{};
    uint32_t len = make_unix_addr(&addr, path);
    CHECK_MSG(call(&d, kBind, static_cast<uint64_t>(server), reinterpret_cast<uint64_t>(&addr), len)
                      .ret == 0,
              "bind failed");
    CHECK_MSG(call(&d, kListen, static_cast<uint64_t>(server), 1).ret == 0, "listen failed");

    net::LinuxSockaddrUn peer{};
    uint32_t peer_len = sizeof(peer);
    r = call(&d, kAccept, static_cast<uint64_t>(server), reinterpret_cast<uint64_t>(&peer),
             reinterpret_cast<uint64_t>(&peer_len));
    CHECK_MSG(r.ret == -1 && r.err == kEagain, "empty nonblocking accept must be EAGAIN");

    // FIONREAD on a connected socket reports queued bytes.
    int sv[2] = {-1, -1};
    CHECK_MSG(
        call(&d, kSocketpair, net::kAfUnix, net::kSockStream, 0, reinterpret_cast<uint64_t>(sv))
                .ret == 0,
        "socketpair failed");
    const char* msg = "abcd";
    CHECK_MSG(
        call(&d, kWrite, static_cast<uint64_t>(sv[0]), reinterpret_cast<uint64_t>(msg), 4).ret == 4,
        "write failed");
    int pending = -1;
    r = call(&d, kIoctl, static_cast<uint64_t>(sv[1]), kFionread,
             reinterpret_cast<uint64_t>(&pending));
    CHECK_MSG(r.ret == 0 && pending == 4, "FIONREAD on socket must report 4 bytes");

    // FIONBIO toggles nonblocking mode through ioctl.
    int on = 1;
    r = call(&d, kIoctl, static_cast<uint64_t>(sv[1]), kFionbio, reinterpret_cast<uint64_t>(&on));
    CHECK_MSG(r.ret == 0, "FIONBIO must succeed");
    char buf[4] = {0};
    CHECK_MSG(
        call(&d, kRead, static_cast<uint64_t>(sv[1]), reinterpret_cast<uint64_t>(buf), 4).ret == 4,
        "nonblocking read of queued data failed");
    r = call(&d, kRead, static_cast<uint64_t>(sv[1]), reinterpret_cast<uint64_t>(buf), 4);
    CHECK_MSG(r.ret == -1 && r.err == kEagain, "nonblocking empty read must be EAGAIN");

    call(&d, kClose, static_cast<uint64_t>(server));
    call(&d, kClose, static_cast<uint64_t>(sv[0]));
    call(&d, kClose, static_cast<uint64_t>(sv[1]));
    ::unlink(path.c_str());
}
