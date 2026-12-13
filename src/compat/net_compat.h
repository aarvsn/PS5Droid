// PS5Droid - Linux socket ABI translation (guest Linux layout <-> host BSD sockets).
//
// The guest ABI is Linux x86_64. Orbis is a FreeBSD descendant whose sockaddr
// layouts differ (sin_len, iovec/msghdr field widths, errno values), so every
// address structure and error code is translated explicitly instead of being
// reinterpreted. Real host sockets back the guest descriptors: this layer is a
// genuine socket implementation for the single-process emulation model, not a
// mock. It is NOT kernel networking re-hosting and it does not claim Android's
// netd/binder networking stack.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "compat/fd_table.h"
#include "compat/linux_abi.h"

namespace ps5droid {
namespace compat {
namespace net {

// ---------------------------------------------------------------------------
// Linux x86_64 socket UAPI values (guest ABI).
// ---------------------------------------------------------------------------

enum LinuxAddrFamily : int {
    kAfUnspec = 0,
    kAfUnix = 1,
    kAfInet = 2,
    kAfInet6 = 10,
};

enum LinuxSockType : int {
    kSockStream = 1,
    kSockDgram = 2,
    kSockRaw = 3,
    kSockRdm = 4,
    kSockSeqpacket = 5,
    kSockTypeMask = 0xf,
    kSockNonblock = 0x800,
    kSockCloexec = 0x80000,
};

enum LinuxShutdownHow : int {
    kShutRd = 0,
    kShutWr = 1,
    kShutRdwr = 2,
};

enum LinuxSocketLevel : int {
    kSolSocket = 1,
    kIpprotoIp = 0,
    kIpprotoTcp = 6,
    kIpprotoUdp = 17,
    kIpprotoIpv6 = 41,
};

enum LinuxSocketOption : int {
    kSoReuseaddr = 2,
    kSoType = 3,
    kSoError = 4,
    kSoDontroute = 5,
    kSoBroadcast = 6,
    kSoSndbuf = 7,
    kSoRcvbuf = 8,
    kSoKeepalive = 9,
    kSoOobinline = 10,
    kSoLinger = 13,
    kSoRcvtimeo = 20,
    kSoSndtimeo = 21,
    kSoAcceptconn = 30,
    kSoRcvlowat = 18,
    kSoSndlowat = 19,
    kSoProtocol = 38,
};

enum LinuxMsgFlag : int {
    kMsgOob = 0x1,
    kMsgPeek = 0x2,
    kMsgDontroute = 0x4,
    kMsgTrunc = 0x20,
    kMsgDontwait = 0x40,
    kMsgEor = 0x80,
    kMsgWaitall = 0x100,
    kMsgNosignal = 0x4000,
    kMsgMore = 0x8000,
};

// Guest-visible structures (Linux x86_64 layouts).
struct LinuxSockaddrIn {
    uint16_t family;
    uint16_t port; // big endian
    uint32_t addr; // big endian
    uint8_t zero[8];
};

struct LinuxSockaddrIn6 {
    uint16_t family;
    uint16_t port; // big endian
    uint32_t flowinfo;
    uint8_t addr[16];
    uint32_t scope_id;
};

struct LinuxSockaddrUn {
    uint16_t family;
    char path[108];
};

struct LinuxIovec {
    void* base;
    uint64_t len;
};

// Linux x86_64 struct msghdr (56 bytes). Deliberately not the host struct:
// FreeBSD uses narrower iovlen/controllen fields.
struct LinuxMsghdr {
    void* name;
    uint32_t namelen;
    uint32_t pad0;
    LinuxIovec* iov;
    uint64_t iovlen;
    void* control;
    uint64_t controllen;
    int32_t flags;
    uint32_t pad1;
};

constexpr uint32_t kSockaddrInSize = 16;
constexpr uint32_t kSockaddrIn6Size = 28;
constexpr uint32_t kSockaddrUnSize = 110;
constexpr size_t kMaxSocketMessage = 1024 * 1024; // per-transaction ceiling
constexpr int kMaxSocketIov = 1024;

// ---------------------------------------------------------------------------
// Error and address translation.
// ---------------------------------------------------------------------------

// Maps a host errno (Linux or FreeBSD) to the Linux errno the guest expects.
int host_errno_to_linux(int host_errno);

// Translates a guest Linux sockaddr to a host sockaddr_storage. Returns false
// with *err set (EINVAL/EAFNOSUPPORT) on malformed or unsupported input.
bool linux_to_host_sockaddr(const void* src, uint32_t len, void* dst, uint32_t dst_cap,
                            uint32_t* dst_len, int* err);

// Translates a host sockaddr back into the guest Linux layout. When the guest
// buffer is too small the address is truncated and *out_len receives the full
// length, matching getsockname/recvfrom semantics.
bool host_to_linux_sockaddr(const void* src, uint32_t len, void* dst, uint32_t dst_cap,
                            uint32_t* out_len, int* err);

// ---------------------------------------------------------------------------
// Host socket object.
// ---------------------------------------------------------------------------

class HostSocket {
  public:
    static std::unique_ptr<HostSocket> create(int domain, int type, int protocol, int* err);
    static bool create_pair(int domain, int type, int protocol, std::unique_ptr<HostSocket>* a,
                            std::unique_ptr<HostSocket>* b, int* err);

    ~HostSocket();
    HostSocket(const HostSocket&) = delete;
    HostSocket& operator=(const HostSocket&) = delete;

    int host_fd() const { return fd_; }
    int domain() const { return domain_; }
    int type() const { return type_; }
    bool nonblocking() const { return nonblocking_; }

    int bind(const void* addr, uint32_t len, int* err);
    int connect(const void* addr, uint32_t len, int* err);
    int listen(int backlog, int* err);
    std::unique_ptr<HostSocket> accept(void* addr, uint32_t* len, int flags, int* err);

    int64_t send(const void* buf, size_t len, int flags, int* err);
    int64_t recv(void* buf, size_t len, int flags, int* err);
    int64_t sendto(const void* buf, size_t len, int flags, const void* addr, uint32_t addr_len,
                   int* err);
    int64_t recvfrom(void* buf, size_t len, int flags, void* addr, uint32_t* addr_len, int* err);
    int64_t sendmsg(const LinuxMsghdr* msg, int flags, int* err);
    int64_t recvmsg(LinuxMsghdr* msg, int flags, int* err);

    int shutdown(int how, int* err);
    int getsockopt(int level, int optname, void* val, uint32_t* len, int* err);
    int setsockopt(int level, int optname, const void* val, uint32_t len, int* err);
    int getsockname(void* addr, uint32_t* len, int* err);
    int getpeername(void* addr, uint32_t* len, int* err);

    int set_nonblocking(bool on, int* err);
    uint32_t readiness() const;
    void close();

  private:
    HostSocket(int fd, int domain, int type) : fd_(fd), domain_(domain), type_(type) {}

    int fd_;
    int domain_;
    int type_;
    bool nonblocking_ = false;
};

// ---------------------------------------------------------------------------
// Guest descriptor wrapper. Installs accepted sockets into the guest table.
// ---------------------------------------------------------------------------

class SocketFdEntry : public FdEntry {
  public:
    SocketFdEntry(CompatFdTable* table, std::unique_ptr<HostSocket> socket, int fd_flags);

    FdType type() const override { return FdType::kSocket; }

    int64_t read(void* buf, size_t count, int64_t offset, int* err) override;
    int64_t write(const void* buf, size_t count, int64_t offset, int* err) override;
    int64_t lseek(int64_t offset, int whence, int* err) override;
    bool fstat(StatBuf* statbuf) override;
    int ioctl(unsigned long request, void* arg, int* err) override;
    void close() override;
    uint32_t readiness() const override;

    int bind(const void* addr, uint32_t len, int* err) override;
    int connect(const void* addr, uint32_t len, int* err) override;
    int listen(int backlog, int* err) override;
    int accept(void* addr, uint32_t* len, int flags, std::shared_ptr<FdEntry>* out,
               int* err) override;
    int64_t sendto(const void* buf, size_t len, int flags, const void* addr, uint32_t addr_len,
                   int* err) override;
    int64_t recvfrom(void* buf, size_t len, int flags, void* addr, uint32_t* addr_len,
                     int* err) override;
    int64_t sendmsg(const void* msg, int flags, int* err) override;
    int64_t recvmsg(void* msg, int flags, int* err) override;
    int shutdown(int how, int* err) override;
    int getsockopt(int level, int optname, void* val, uint32_t* len, int* err) override;
    int setsockopt(int level, int optname, const void* val, uint32_t len, int* err) override;
    int getsockname(void* addr, uint32_t* len, int* err) override;
    int getpeername(void* addr, uint32_t* len, int* err) override;

  private:
    CompatFdTable* table_;
    std::unique_ptr<HostSocket> socket_;
};

// Creates a guest socket descriptor in `table`. Returns the fd or a negative
// Linux errno.
int create_guest_socket(CompatFdTable* table, int domain, int type, int protocol);

// Creates a connected pair of guest socket descriptors (socketpair).
int create_guest_socketpair(CompatFdTable* table, int domain, int type, int protocol,
                            int guest_fds[2]);

} // namespace net
} // namespace compat
} // namespace ps5droid
