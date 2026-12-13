// PS5Droid - Linux socket ABI translation (implementation).
#include "compat/net_compat.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

namespace ps5droid {
namespace compat {
namespace net {

namespace {

int to_host_domain(int guest_domain) {
    switch (guest_domain) {
    case kAfUnix:
        return AF_UNIX;
    case kAfInet:
        return AF_INET;
#ifdef AF_INET6
    case kAfInet6:
        return AF_INET6;
#endif
    default:
        return -1;
    }
}

int to_host_level(int guest_level) {
    switch (guest_level) {
    case kSolSocket:
        return SOL_SOCKET;
    case kIpprotoIp:
        return IPPROTO_IP;
    case kIpprotoTcp:
        return IPPROTO_TCP;
    case kIpprotoUdp:
        return IPPROTO_UDP;
#ifdef IPPROTO_IPV6
    case kIpprotoIpv6:
        return IPPROTO_IPV6;
#endif
    default:
        return -1;
    }
}

int to_host_optname(int guest_level, int guest_opt) {
    if (guest_level != kSolSocket)
        return guest_opt;
    switch (guest_opt) {
    case kSoReuseaddr:
        return SO_REUSEADDR;
    case kSoType:
        return SO_TYPE;
    case kSoError:
        return SO_ERROR;
    case kSoDontroute:
        return SO_DONTROUTE;
    case kSoBroadcast:
        return SO_BROADCAST;
    case kSoSndbuf:
        return SO_SNDBUF;
    case kSoRcvbuf:
        return SO_RCVBUF;
    case kSoKeepalive:
        return SO_KEEPALIVE;
    case kSoOobinline:
        return SO_OOBINLINE;
    case kSoLinger:
        return SO_LINGER;
    case kSoRcvtimeo:
        return SO_RCVTIMEO;
    case kSoSndtimeo:
        return SO_SNDTIMEO;
#ifdef SO_ACCEPTCONN
    case kSoAcceptconn:
        return SO_ACCEPTCONN;
#endif
    case kSoRcvlowat:
        return SO_RCVLOWAT;
    case kSoSndlowat:
        return SO_SNDLOWAT;
#ifdef SO_PROTOCOL
    case kSoProtocol:
        return SO_PROTOCOL;
#endif
    default:
        return -1;
    }
}

int to_host_shutdown(int how) {
    switch (how) {
    case kShutRd:
        return SHUT_RD;
    case kShutWr:
        return SHUT_WR;
    case kShutRdwr:
        return SHUT_RDWR;
    default:
        return -1;
    }
}

bool map_host_msg_flag(int guest_flags, int guest_flag, int host_flag, int* out) {
    if ((guest_flags & guest_flag) == 0)
        return true;
    *out |= host_flag;
    return true;
}

int to_host_msg_flags(int guest_flags, int* err) {
    int out = 0;
    bool unsupported_flag = false;
#ifdef MSG_OOB
    map_host_msg_flag(guest_flags, kMsgOob, MSG_OOB, &out);
#else
    if (guest_flags & kMsgOob)
        unsupported_flag = true;
#endif
#ifdef MSG_PEEK
    map_host_msg_flag(guest_flags, kMsgPeek, MSG_PEEK, &out);
#else
    if (guest_flags & kMsgPeek)
        unsupported_flag = true;
#endif
#ifdef MSG_DONTROUTE
    map_host_msg_flag(guest_flags, kMsgDontroute, MSG_DONTROUTE, &out);
#else
    if (guest_flags & kMsgDontroute)
        unsupported_flag = true;
#endif
#ifdef MSG_TRUNC
    map_host_msg_flag(guest_flags, kMsgTrunc, MSG_TRUNC, &out);
#else
    if (guest_flags & kMsgTrunc)
        unsupported_flag = true;
#endif
#ifdef MSG_DONTWAIT
    map_host_msg_flag(guest_flags, kMsgDontwait, MSG_DONTWAIT, &out);
#else
    if (guest_flags & kMsgDontwait)
        unsupported_flag = true;
#endif
#ifdef MSG_EOR
    map_host_msg_flag(guest_flags, kMsgEor, MSG_EOR, &out);
#else
    if (guest_flags & kMsgEor)
        unsupported_flag = true;
#endif
#ifdef MSG_WAITALL
    map_host_msg_flag(guest_flags, kMsgWaitall, MSG_WAITALL, &out);
#else
    if (guest_flags & kMsgWaitall)
        unsupported_flag = true;
#endif
#ifdef MSG_NOSIGNAL
    map_host_msg_flag(guest_flags, kMsgNosignal, MSG_NOSIGNAL, &out);
#else
    if (guest_flags & kMsgNosignal)
        unsupported_flag = true;
#endif
#ifdef MSG_MORE
    map_host_msg_flag(guest_flags, kMsgMore, MSG_MORE, &out);
#else
    if (guest_flags & kMsgMore)
        unsupported_flag = true;
#endif
    if (unsupported_flag) {
        if (err)
            *err = linux_abi::kEopnotsupp;
        return -1;
    }
    return out;
}

int to_guest_msg_flags(int host_flags) {
    int out = 0;
#ifdef MSG_OOB
    if (host_flags & MSG_OOB)
        out |= kMsgOob;
#endif
#ifdef MSG_PEEK
    if (host_flags & MSG_PEEK)
        out |= kMsgPeek;
#endif
#ifdef MSG_DONTROUTE
    if (host_flags & MSG_DONTROUTE)
        out |= kMsgDontroute;
#endif
#ifdef MSG_TRUNC
    if (host_flags & MSG_TRUNC)
        out |= kMsgTrunc;
#endif
#ifdef MSG_DONTWAIT
    if (host_flags & MSG_DONTWAIT)
        out |= kMsgDontwait;
#endif
#ifdef MSG_EOR
    if (host_flags & MSG_EOR)
        out |= kMsgEor;
#endif
#ifdef MSG_WAITALL
    if (host_flags & MSG_WAITALL)
        out |= kMsgWaitall;
#endif
#ifdef MSG_NOSIGNAL
    if (host_flags & MSG_NOSIGNAL)
        out |= kMsgNosignal;
#endif
#ifdef MSG_MORE
    if (host_flags & MSG_MORE)
        out |= kMsgMore;
#endif
    return out;
}

int apply_socket_flags(int fd, int guest_flags, int* err) {
    const int allowed = kSockTypeMask | kSockNonblock | kSockCloexec;
    if ((guest_flags & ~allowed) != 0) {
        if (err)
            *err = linux_abi::kEinval;
        return -1;
    }
    if ((guest_flags & kSockNonblock) != 0) {
        int fl = ::fcntl(fd, F_GETFL, 0);
        if (fl < 0 || ::fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) {
            if (err)
                *err = host_errno_to_linux(errno);
            return -1;
        }
    }
    if ((guest_flags & kSockCloexec) != 0) {
        int fdfl = ::fcntl(fd, F_GETFD, 0);
        if (fdfl < 0 || ::fcntl(fd, F_SETFD, fdfl | FD_CLOEXEC) < 0) {
            if (err)
                *err = host_errno_to_linux(errno);
            return -1;
        }
    }
    return 0;
}

int host_socket_type(int guest_type) {
    const int base = guest_type & kSockTypeMask;
    switch (base) {
    case kSockStream:
        return SOCK_STREAM;
    case kSockDgram:
        return SOCK_DGRAM;
    case kSockRaw:
        return SOCK_RAW;
#ifdef SOCK_SEQPACKET
    case kSockSeqpacket:
        return SOCK_SEQPACKET;
#endif
    default:
        return -1;
    }
}

} // namespace

int host_errno_to_linux(int e) {
    using namespace linux_abi;
    switch (e) {
    case 0:
        return 0;
    case EPERM:
        return kEperm;
    case ENOENT:
        return kEnoent;
    case EINTR:
        return kEintr;
    case EIO:
        return kEio;
    case EBADF:
        return kEbadf;
    case EAGAIN:
        return kEagain;
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
        return kEagain;
#endif
    case ENOMEM:
        return kEnomem;
    case EACCES:
        return kEaccess;
    case EFAULT:
        return kEfault;
    case EBUSY:
        return kEbusy;
    case EEXIST:
        return kEexist;
    case ENODEV:
        return kEnodev;
    case ENOTDIR:
        return kEnotdir;
    case EISDIR:
        return kEisdir;
    case EINVAL:
        return kEinval;
    case ENFILE:
        return kEnfile;
    case EMFILE:
        return kEmfile;
    case ENOTTY:
        return kEnotty;
    case ENOSPC:
        return kEnospc;
    case EPIPE:
        return kEpipe;
    case ERANGE:
        return kErange;
    case ENOSYS:
        return kEnosys;
    case ETIMEDOUT:
        return kEtimedout;
    case ESPIPE:
        return kEspipe;
    case EOPNOTSUPP:
        return kEopnotsupp;
    case ENOTSOCK:
        return kEnotsock;
    case EAFNOSUPPORT:
        return kEafnosupport;
    case EPROTONOSUPPORT:
        return kEprotonosupport;
    case EADDRINUSE:
        return kEaddrinuse;
    case EADDRNOTAVAIL:
        return kEaddrnotavail;
    case ECONNREFUSED:
        return kEconnrefused;
    case ECONNRESET:
        return kEconnreset;
    case ENOTCONN:
        return kEnotconn;
    case EISCONN:
        return kEisconn;
    case EMSGSIZE:
        return kEmsgsize;
    case ENOBUFS:
        return kEnobufs;
    case ENOPROTOOPT:
        return kEnoprotoopt;
    case EHOSTUNREACH:
        return kEhostunreach;
    case ENETUNREACH:
        return kEnetunreach;
    case EINPROGRESS:
        return kEinprogress;
    case EALREADY:
        return kEalready;
    case ECONNABORTED:
        return kEconnaborted;
    case EDESTADDRREQ:
        return kEdestaddrreq;
    case EPROTO:
        return kEproto;
    case ENETDOWN:
        return kEnetdown;
    case ENETRESET:
        return kEnetreset;
    default:
        return kEio;
    }
}

bool linux_to_host_sockaddr(const void* src, uint32_t len, void* dst, uint32_t dst_cap,
                            uint32_t* dst_len, int* err) {
    if (err)
        *err = 0;
    if (src == nullptr || len < 2 || dst == nullptr || dst_len == nullptr) {
        if (err)
            *err = linux_abi::kEinval;
        return false;
    }
    uint16_t family = 0;
    std::memcpy(&family, src, sizeof(family));

    if (family == kAfUnix) {
        if (len < 2 || len > kSockaddrUnSize) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        sockaddr_un out{};
        out.sun_family = AF_UNIX;
        uint32_t path_len = len - 2;
        if (path_len > sizeof(out.sun_path)) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        std::memcpy(out.sun_path, static_cast<const char*>(src) + 2, path_len);
#if defined(PS5DROID_PLATFORM_PS5) || defined(__FreeBSD__)
        if (path_len > 0 && out.sun_path[0] == '\0') {
            if (err)
                *err = linux_abi::kEafnosupport;
            return false; // abstract namespace is Linux-only
        }
        out.sun_len = static_cast<uint8_t>(offsetof(sockaddr_un, sun_path) + path_len);
#endif
        uint32_t host_len = static_cast<uint32_t>(offsetof(sockaddr_un, sun_path)) + path_len;
        if (path_len > 0 && path_len < sizeof(out.sun_path) && out.sun_path[path_len - 1] != '\0') {
            out.sun_path[path_len] = '\0';
            ++host_len;
        }
        if (host_len > dst_cap) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        std::memcpy(dst, &out, host_len);
        *dst_len = host_len;
        return true;
    }

    if (family == kAfInet) {
        if (len < kSockaddrInSize) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        LinuxSockaddrIn in{};
        std::memcpy(&in, src, sizeof(in));
        sockaddr_in out{};
        out.sin_family = AF_INET;
        out.sin_port = in.port;
        std::memcpy(&out.sin_addr.s_addr, &in.addr, sizeof(in.addr));
#if defined(PS5DROID_PLATFORM_PS5) || defined(__FreeBSD__)
        out.sin_len = static_cast<uint8_t>(sizeof(out));
#endif
        if (sizeof(out) > dst_cap) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        std::memcpy(dst, &out, sizeof(out));
        *dst_len = static_cast<uint32_t>(sizeof(out));
        return true;
    }

#ifdef AF_INET6
    if (family == kAfInet6) {
        if (len < kSockaddrIn6Size) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        LinuxSockaddrIn6 in{};
        std::memcpy(&in, src, sizeof(in));
        sockaddr_in6 out{};
        out.sin6_family = AF_INET6;
        out.sin6_port = in.port;
        out.sin6_flowinfo = in.flowinfo;
        std::memcpy(&out.sin6_addr, in.addr, sizeof(in.addr));
        out.sin6_scope_id = in.scope_id;
#if defined(PS5DROID_PLATFORM_PS5) || defined(__FreeBSD__)
        out.sin6_len = static_cast<uint8_t>(sizeof(out));
#endif
        if (sizeof(out) > dst_cap) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        std::memcpy(dst, &out, sizeof(out));
        *dst_len = static_cast<uint32_t>(sizeof(out));
        return true;
    }
#endif

    if (err)
        *err = linux_abi::kEafnosupport;
    return false;
}

bool host_to_linux_sockaddr(const void* src, uint32_t len, void* dst, uint32_t dst_cap,
                            uint32_t* out_len, int* err) {
    if (err)
        *err = 0;
    if (src == nullptr || dst == nullptr || out_len == nullptr || len < 2) {
        if (err)
            *err = linux_abi::kEinval;
        return false;
    }

    uint16_t guest_family = 0;
    std::memcpy(&guest_family, src, sizeof(guest_family));
    int family = guest_family;
#if defined(PS5DROID_PLATFORM_PS5) || defined(__FreeBSD__)
    // sockaddr_storage.ss_family is at offset 0 in the BSD layout.
    const auto* raw = static_cast<const sockaddr*>(src);
    family = raw->sa_family;
#endif

    if (family == AF_UNIX) {
        if (len < static_cast<uint32_t>(offsetof(sockaddr_un, sun_path))) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        uint32_t path_len = len - static_cast<uint32_t>(offsetof(sockaddr_un, sun_path));
        const auto* un = static_cast<const sockaddr_un*>(src);
        path_len = std::min<uint32_t>(path_len, sizeof(un->sun_path));
        LinuxSockaddrUn out{};
        out.family = kAfUnix;
        std::memcpy(out.path, un->sun_path, path_len);
        uint32_t needed = 2 + path_len;
        *out_len = needed;
        uint32_t copy = std::min(needed, dst_cap);
        std::memcpy(dst, &out, copy);
        return true;
    }

    if (family == AF_INET) {
        if (len < static_cast<uint32_t>(sizeof(sockaddr_in))) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        const auto* in = static_cast<const sockaddr_in*>(src);
        LinuxSockaddrIn out{};
        out.family = kAfInet;
        out.port = in->sin_port;
        std::memcpy(&out.addr, &in->sin_addr.s_addr, sizeof(out.addr));
        *out_len = kSockaddrInSize;
        std::memcpy(dst, &out, std::min<uint32_t>(kSockaddrInSize, dst_cap));
        return true;
    }

#ifdef AF_INET6
    if (family == AF_INET6) {
        if (len < static_cast<uint32_t>(sizeof(sockaddr_in6))) {
            if (err)
                *err = linux_abi::kEinval;
            return false;
        }
        const auto* in = static_cast<const sockaddr_in6*>(src);
        LinuxSockaddrIn6 out{};
        out.family = kAfInet6;
        out.port = in->sin6_port;
        out.flowinfo = in->sin6_flowinfo;
        std::memcpy(out.addr, &in->sin6_addr, sizeof(out.addr));
        out.scope_id = in->sin6_scope_id;
        *out_len = kSockaddrIn6Size;
        std::memcpy(dst, &out, std::min<uint32_t>(kSockaddrIn6Size, dst_cap));
        return true;
    }
#endif

    if (err)
        *err = linux_abi::kEafnosupport;
    return false;
}

std::unique_ptr<HostSocket> HostSocket::create(int domain, int type, int protocol, int* err) {
    if (err)
        *err = 0;
    const int host_domain = to_host_domain(domain);
    const int host_type = host_socket_type(type);
    if (host_domain < 0 || host_type < 0) {
        if (err)
            *err = host_domain < 0 ? linux_abi::kEafnosupport : linux_abi::kEinval;
        return nullptr;
    }
    int fd = ::socket(host_domain, host_type, protocol);
    if (fd < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return nullptr;
    }
    if (apply_socket_flags(fd, type, err) != 0) {
        ::close(fd);
        return nullptr;
    }
    auto sock = std::unique_ptr<HostSocket>(new HostSocket(fd, domain, type & kSockTypeMask));
    sock->nonblocking_ = (type & kSockNonblock) != 0;
    return sock;
}

bool HostSocket::create_pair(int domain, int type, int protocol, std::unique_ptr<HostSocket>* a,
                             std::unique_ptr<HostSocket>* b, int* err) {
    if (err)
        *err = 0;
    if (a == nullptr || b == nullptr) {
        if (err)
            *err = linux_abi::kEfault;
        return false;
    }
    const int host_domain = to_host_domain(domain);
    const int host_type = host_socket_type(type);
    if (host_domain < 0 || host_type < 0) {
        if (err)
            *err = host_domain < 0 ? linux_abi::kEafnosupport : linux_abi::kEinval;
        return false;
    }
    int sv[2] = {-1, -1};
    if (::socketpair(host_domain, host_type, protocol, sv) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return false;
    }
    if (apply_socket_flags(sv[0], type, err) != 0) {
        ::close(sv[0]);
        ::close(sv[1]);
        return false;
    }
    if (apply_socket_flags(sv[1], type, err) != 0) {
        ::close(sv[0]);
        ::close(sv[1]);
        return false;
    }
    auto first = std::unique_ptr<HostSocket>(new HostSocket(sv[0], domain, type & kSockTypeMask));
    auto second = std::unique_ptr<HostSocket>(new HostSocket(sv[1], domain, type & kSockTypeMask));
    first->nonblocking_ = second->nonblocking_ = (type & kSockNonblock) != 0;
    *a = std::move(first);
    *b = std::move(second);
    return true;
}

HostSocket::~HostSocket() {
    close();
}

void HostSocket::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

int HostSocket::bind(const void* addr, uint32_t len, int* err) {
    unsigned char storage[sizeof(sockaddr_storage) + 16] = {0};
    uint32_t host_len = 0;
    if (!linux_to_host_sockaddr(addr, len, storage, sizeof(storage), &host_len, err))
        return -1;
    if (::bind(fd_, reinterpret_cast<const sockaddr*>(storage), static_cast<socklen_t>(host_len)) !=
        0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return 0;
}

int HostSocket::connect(const void* addr, uint32_t len, int* err) {
    unsigned char storage[sizeof(sockaddr_storage) + 16] = {0};
    uint32_t host_len = 0;
    if (!linux_to_host_sockaddr(addr, len, storage, sizeof(storage), &host_len, err))
        return -1;
    if (::connect(fd_, reinterpret_cast<const sockaddr*>(storage),
                  static_cast<socklen_t>(host_len)) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return 0;
}

int HostSocket::listen(int backlog, int* err) {
    if (backlog < 0) {
        if (err)
            *err = linux_abi::kEinval;
        return -1;
    }
    if (::listen(fd_, backlog) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return 0;
}

std::unique_ptr<HostSocket> HostSocket::accept(void* addr, uint32_t* len, int flags, int* err) {
    if (err)
        *err = 0;
    if ((flags & ~(kSockNonblock | kSockCloexec)) != 0) {
        if (err)
            *err = linux_abi::kEinval;
        return nullptr;
    }
    sockaddr_storage ss{};
    socklen_t sl = sizeof(ss);
    int nfd =
        ::accept(fd_, addr ? reinterpret_cast<sockaddr*>(&ss) : nullptr, addr ? &sl : nullptr);
    if (nfd < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return nullptr;
    }
    if (addr && len) {
        uint32_t out_len = 0;
        if (!host_to_linux_sockaddr(&ss, static_cast<uint32_t>(sl), addr, *len, &out_len, err)) {
            ::close(nfd);
            return nullptr;
        }
        *len = out_len;
    }
    if (apply_socket_flags(nfd, flags, err) != 0) {
        ::close(nfd);
        return nullptr;
    }
    auto sock = std::unique_ptr<HostSocket>(new HostSocket(nfd, domain_, type_));
    sock->nonblocking_ = nonblocking_ || (flags & kSockNonblock) != 0;
    return sock;
}

int64_t HostSocket::send(const void* buf, size_t len, int flags, int* err) {
    int host_flags = to_host_msg_flags(flags, err);
    if (host_flags < 0)
        return -1;
    ssize_t n = ::send(fd_, buf, len, host_flags);
    if (n < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return static_cast<int64_t>(n);
}

int64_t HostSocket::recv(void* buf, size_t len, int flags, int* err) {
    int host_flags = to_host_msg_flags(flags, err);
    if (host_flags < 0)
        return -1;
    ssize_t n = ::recv(fd_, buf, len, host_flags);
    if (n < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return static_cast<int64_t>(n);
}

int64_t HostSocket::sendto(const void* buf, size_t len, int flags, const void* addr,
                           uint32_t addr_len, int* err) {
    unsigned char storage[sizeof(sockaddr_storage) + 16] = {0};
    uint32_t host_len = 0;
    const sockaddr* sa = nullptr;
    if (addr != nullptr) {
        if (!linux_to_host_sockaddr(addr, addr_len, storage, sizeof(storage), &host_len, err))
            return -1;
        sa = reinterpret_cast<const sockaddr*>(storage);
    }
    int host_flags = to_host_msg_flags(flags, err);
    if (host_flags < 0)
        return -1;
    ssize_t n = ::sendto(fd_, buf, len, host_flags, sa, static_cast<socklen_t>(host_len));
    if (n < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return static_cast<int64_t>(n);
}

int64_t HostSocket::recvfrom(void* buf, size_t len, int flags, void* addr, uint32_t* addr_len,
                             int* err) {
    sockaddr_storage ss{};
    socklen_t sl = sizeof(ss);
    int host_flags = to_host_msg_flags(flags, err);
    if (host_flags < 0)
        return -1;
    ssize_t n = ::recvfrom(fd_, buf, len, host_flags,
                           addr ? reinterpret_cast<sockaddr*>(&ss) : nullptr, addr ? &sl : nullptr);
    if (n < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    if (addr && addr_len) {
        uint32_t out_len = 0;
        if (!host_to_linux_sockaddr(&ss, static_cast<uint32_t>(sl), addr, *addr_len, &out_len,
                                    err)) {
            return -1;
        }
        *addr_len = out_len;
    }
    return static_cast<int64_t>(n);
}

int64_t HostSocket::sendmsg(const LinuxMsghdr* msg, int flags, int* err) {
    if (msg == nullptr) {
        if (err)
            *err = linux_abi::kEfault;
        return -1;
    }
    if (msg->iovlen > kMaxSocketIov || (msg->iovlen > 0 && msg->iov == nullptr)) {
        if (err)
            *err = msg->iovlen > kMaxSocketIov ? linux_abi::kEmsgsize : linux_abi::kEfault;
        return -1;
    }
    if (msg->control != nullptr && msg->controllen > 0) {
        if (err)
            *err = linux_abi::kEopnotsupp;
        return -1;
    }
    uint64_t total = 0;
    std::vector<iovec> iov(static_cast<size_t>(msg->iovlen));
    for (uint64_t i = 0; i < msg->iovlen; ++i) {
        if (msg->iov[i].len > kMaxSocketMessage || total + msg->iov[i].len > kMaxSocketMessage) {
            if (err)
                *err = linux_abi::kEmsgsize;
            return -1;
        }
        total += msg->iov[i].len;
        iov[static_cast<size_t>(i)].iov_base = msg->iov[i].base;
        iov[static_cast<size_t>(i)].iov_len = static_cast<size_t>(msg->iov[i].len);
    }
    unsigned char storage[sizeof(sockaddr_storage) + 16] = {0};
    uint32_t host_len = 0;
    sockaddr* sa = nullptr;
    if (msg->name != nullptr && msg->namelen > 0) {
        if (!linux_to_host_sockaddr(msg->name, msg->namelen, storage, sizeof(storage), &host_len,
                                    err)) {
            return -1;
        }
        sa = reinterpret_cast<sockaddr*>(storage);
    }
    msghdr host{};
    host.msg_name = sa;
    host.msg_namelen = static_cast<socklen_t>(host_len);
    host.msg_iov = iov.empty() ? nullptr : iov.data();
    host.msg_iovlen = static_cast<decltype(host.msg_iovlen)>(iov.size());
    int host_flags = to_host_msg_flags(flags, err);
    if (host_flags < 0)
        return -1;
    ssize_t n = ::sendmsg(fd_, &host, host_flags);
    if (n < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return static_cast<int64_t>(n);
}

int64_t HostSocket::recvmsg(LinuxMsghdr* msg, int flags, int* err) {
    if (msg == nullptr) {
        if (err)
            *err = linux_abi::kEfault;
        return -1;
    }
    if (msg->iovlen > kMaxSocketIov || (msg->iovlen > 0 && msg->iov == nullptr)) {
        if (err)
            *err = msg->iovlen > kMaxSocketIov ? linux_abi::kEmsgsize : linux_abi::kEfault;
        return -1;
    }
    if (msg->control != nullptr && msg->controllen > 0) {
        if (err)
            *err = linux_abi::kEopnotsupp;
        return -1;
    }
    uint64_t total = 0;
    std::vector<iovec> iov(static_cast<size_t>(msg->iovlen));
    for (uint64_t i = 0; i < msg->iovlen; ++i) {
        if (msg->iov[i].len > kMaxSocketMessage || total + msg->iov[i].len > kMaxSocketMessage) {
            if (err)
                *err = linux_abi::kEmsgsize;
            return -1;
        }
        total += msg->iov[i].len;
        iov[static_cast<size_t>(i)].iov_base = msg->iov[i].base;
        iov[static_cast<size_t>(i)].iov_len = static_cast<size_t>(msg->iov[i].len);
    }
    sockaddr_storage ss{};
    msghdr host{};
    host.msg_name = msg->name ? &ss : nullptr;
    host.msg_namelen = msg->name ? sizeof(ss) : 0;
    host.msg_iov = iov.empty() ? nullptr : iov.data();
    host.msg_iovlen = static_cast<decltype(host.msg_iovlen)>(iov.size());
    int host_flags = to_host_msg_flags(flags, err);
    if (host_flags < 0)
        return -1;
    ssize_t n = ::recvmsg(fd_, &host, host_flags);
    if (n < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    if (msg->name && msg->namelen > 0) {
        uint32_t out_len = 0;
        if (!host_to_linux_sockaddr(&ss, static_cast<uint32_t>(host.msg_namelen), msg->name,
                                    msg->namelen, &out_len, err)) {
            return -1;
        }
        msg->namelen = out_len;
    }
    msg->controllen = 0;
    msg->flags = to_guest_msg_flags(host.msg_flags);
    return static_cast<int64_t>(n);
}

int HostSocket::shutdown(int how, int* err) {
    const int host_how = to_host_shutdown(how);
    if (host_how < 0) {
        if (err)
            *err = linux_abi::kEinval;
        return -1;
    }
    if (::shutdown(fd_, host_how) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return 0;
}

int HostSocket::getsockopt(int level, int optname, void* val, uint32_t* len, int* err) {
    if (len == nullptr || (val == nullptr && *len > 0)) {
        if (err)
            *err = linux_abi::kEfault;
        return -1;
    }
    const int host_level = to_host_level(level);
    const int host_opt = to_host_optname(level, optname);
    if (host_level < 0 || host_opt < 0) {
        if (err)
            *err = linux_abi::kEnoprotoopt;
        return -1;
    }
    socklen_t host_len = static_cast<socklen_t>(*len);
    if (::getsockopt(fd_, host_level, host_opt, val, &host_len) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    *len = static_cast<uint32_t>(host_len);
    if (level == kSolSocket && optname == kSoType && *len >= sizeof(int) && val != nullptr) {
        *static_cast<int*>(val) = type_;
    }
    return 0;
}

int HostSocket::setsockopt(int level, int optname, const void* val, uint32_t len, int* err) {
    if (val == nullptr && len > 0) {
        if (err)
            *err = linux_abi::kEfault;
        return -1;
    }
    const int host_level = to_host_level(level);
    const int host_opt = to_host_optname(level, optname);
    if (host_level < 0 || host_opt < 0) {
        if (err)
            *err = linux_abi::kEnoprotoopt;
        return -1;
    }
    if (::setsockopt(fd_, host_level, host_opt, val, static_cast<socklen_t>(len)) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    return 0;
}

int HostSocket::getsockname(void* addr, uint32_t* len, int* err) {
    if (addr == nullptr || len == nullptr) {
        if (err)
            *err = linux_abi::kEfault;
        return -1;
    }
    sockaddr_storage ss{};
    socklen_t sl = sizeof(ss);
    if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&ss), &sl) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    uint32_t out_len = 0;
    if (!host_to_linux_sockaddr(&ss, static_cast<uint32_t>(sl), addr, *len, &out_len, err))
        return -1;
    *len = out_len;
    return 0;
}

int HostSocket::getpeername(void* addr, uint32_t* len, int* err) {
    if (addr == nullptr || len == nullptr) {
        if (err)
            *err = linux_abi::kEfault;
        return -1;
    }
    sockaddr_storage ss{};
    socklen_t sl = sizeof(ss);
    if (::getpeername(fd_, reinterpret_cast<sockaddr*>(&ss), &sl) != 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    uint32_t out_len = 0;
    if (!host_to_linux_sockaddr(&ss, static_cast<uint32_t>(sl), addr, *len, &out_len, err))
        return -1;
    *len = out_len;
    return 0;
}

int HostSocket::set_nonblocking(bool on, int* err) {
    int fl = ::fcntl(fd_, F_GETFL, 0);
    if (fl < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    int next = on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK);
    if (::fcntl(fd_, F_SETFL, next) < 0) {
        if (err)
            *err = host_errno_to_linux(errno);
        return -1;
    }
    nonblocking_ = on;
    return 0;
}

uint32_t HostSocket::readiness() const {
    pollfd p{};
    p.fd = fd_;
    p.events = POLLIN | POLLOUT;
    p.revents = 0;
    int r = ::poll(&p, 1, 0);
    if (r <= 0)
        return 0;
    uint32_t mask = 0;
    if ((p.revents & POLLIN) != 0)
        mask |= linux_abi::kEpollIn;
    if ((p.revents & POLLOUT) != 0)
        mask |= linux_abi::kEpollOut;
    if ((p.revents & (POLLERR | POLLNVAL)) != 0)
        mask |= linux_abi::kEpollErr;
    if ((p.revents & POLLHUP) != 0)
        mask |= linux_abi::kEpollHup;
    return mask;
}

SocketFdEntry::SocketFdEntry(CompatFdTable* table, std::unique_ptr<HostSocket> socket, int fd_flags)
    : table_(table), socket_(std::move(socket)) {
    (void)fd_flags;
}

int64_t SocketFdEntry::read(void* buf, size_t count, int64_t offset, int* err) {
    if (offset >= 0) {
        set_err(err, linux_abi::kEspipe);
        return -1;
    }
    if (!socket_) {
        set_err(err, linux_abi::kEbadf);
        return -1;
    }
    return socket_->recv(buf, count, 0, err);
}

int64_t SocketFdEntry::write(const void* buf, size_t count, int64_t offset, int* err) {
    if (offset >= 0) {
        set_err(err, linux_abi::kEspipe);
        return -1;
    }
    if (!socket_) {
        set_err(err, linux_abi::kEbadf);
        return -1;
    }
    return socket_->send(buf, count, 0, err);
}

int64_t SocketFdEntry::lseek(int64_t, int, int* err) {
    set_err(err, linux_abi::kEspipe);
    return -1;
}

bool SocketFdEntry::fstat(StatBuf* statbuf) {
    if (!statbuf)
        return false;
    std::memset(statbuf, 0, sizeof(*statbuf));
    statbuf->st_mode = 0140666; // S_IFSOCK | 0666
    statbuf->st_nlink = 1;
    return true;
}

int SocketFdEntry::ioctl(unsigned long request, void* arg, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEbadf);
        return -1;
    }
    if (request == linux_abi::kFionread) {
        if (!arg) {
            set_err(err, linux_abi::kEfault);
            return -1;
        }
        int pending = 0;
        if (::ioctl(socket_->host_fd(), FIONREAD, &pending) != 0) {
            set_err(err, host_errno_to_linux(errno));
            return -1;
        }
        *static_cast<int*>(arg) = pending;
        return 0;
    }
    if (request == linux_abi::kFionbio) {
        if (!arg) {
            set_err(err, linux_abi::kEfault);
            return -1;
        }
        return socket_->set_nonblocking(*static_cast<const int*>(arg) != 0, err);
    }
    set_err(err, linux_abi::kEnotty);
    return -1;
}

void SocketFdEntry::close() {
    if (socket_) {
        socket_->close();
        socket_.reset();
    }
}

uint32_t SocketFdEntry::readiness() const {
    return socket_ ? socket_->readiness() : 0;
}

int SocketFdEntry::bind(const void* addr, uint32_t len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->bind(addr, len, err);
}

int SocketFdEntry::connect(const void* addr, uint32_t len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->connect(addr, len, err);
}

int SocketFdEntry::listen(int backlog, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->listen(backlog, err);
}

int SocketFdEntry::accept(void* addr, uint32_t* len, int flags, std::shared_ptr<FdEntry>* out,
                          int* err) {
    if (!socket_ || !table_ || !out) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    std::unique_ptr<HostSocket> accepted = socket_->accept(addr, len, flags, err);
    if (!accepted)
        return -1;
    int fd_flags = (flags & kSockCloexec) ? linux_abi::kFdCloexec : 0;
    auto entry = std::make_shared<SocketFdEntry>(table_, std::move(accepted), fd_flags);
    int fd = table_->install_entry(entry, fd_flags);
    if (fd < 0) {
        set_err(err, -fd);
        return -1;
    }
    *out = entry;
    return fd;
}

int64_t SocketFdEntry::sendto(const void* buf, size_t len, int flags, const void* addr,
                              uint32_t addr_len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->sendto(buf, len, flags, addr, addr_len, err);
}

int64_t SocketFdEntry::recvfrom(void* buf, size_t len, int flags, void* addr, uint32_t* addr_len,
                                int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->recvfrom(buf, len, flags, addr, addr_len, err);
}

int64_t SocketFdEntry::sendmsg(const void* msg, int flags, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->sendmsg(static_cast<const LinuxMsghdr*>(msg), flags, err);
}

int64_t SocketFdEntry::recvmsg(void* msg, int flags, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->recvmsg(static_cast<LinuxMsghdr*>(msg), flags, err);
}

int SocketFdEntry::shutdown(int how, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->shutdown(how, err);
}

int SocketFdEntry::getsockopt(int level, int optname, void* val, uint32_t* len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->getsockopt(level, optname, val, len, err);
}

int SocketFdEntry::setsockopt(int level, int optname, const void* val, uint32_t len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->setsockopt(level, optname, val, len, err);
}

int SocketFdEntry::getsockname(void* addr, uint32_t* len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->getsockname(addr, len, err);
}

int SocketFdEntry::getpeername(void* addr, uint32_t* len, int* err) {
    if (!socket_) {
        set_err(err, linux_abi::kEnotsock);
        return -1;
    }
    return socket_->getpeername(addr, len, err);
}

int create_guest_socket(CompatFdTable* table, int domain, int type, int protocol) {
    if (!table)
        return -linux_abi::kEbadf;
    int err = 0;
    std::unique_ptr<HostSocket> sock = HostSocket::create(domain, type, protocol, &err);
    if (!sock)
        return -err;
    int fd_flags = (type & kSockCloexec) ? linux_abi::kFdCloexec : 0;
    auto entry = std::make_shared<SocketFdEntry>(table, std::move(sock), fd_flags);
    return table->install_entry(entry, fd_flags);
}

int create_guest_socketpair(CompatFdTable* table, int domain, int type, int protocol,
                            int guest_fds[2]) {
    if (!table || !guest_fds)
        return -linux_abi::kEfault;
    int err = 0;
    std::unique_ptr<HostSocket> a;
    std::unique_ptr<HostSocket> b;
    if (!HostSocket::create_pair(domain, type, protocol, &a, &b, &err))
        return -err;
    int fd_flags = (type & kSockCloexec) ? linux_abi::kFdCloexec : 0;
    auto ea = std::make_shared<SocketFdEntry>(table, std::move(a), fd_flags);
    auto eb = std::make_shared<SocketFdEntry>(table, std::move(b), fd_flags);
    int fda = table->install_entry(ea, fd_flags);
    if (fda < 0)
        return fda;
    int fdb = table->install_entry(eb, fd_flags);
    if (fdb < 0) {
        table->close(fda);
        return fdb;
    }
    guest_fds[0] = fda;
    guest_fds[1] = fdb;
    return 0;
}

} // namespace net
} // namespace compat
} // namespace ps5droid
