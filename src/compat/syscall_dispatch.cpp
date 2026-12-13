// PS5Droid - Linux syscall dispatch experiment (implementation).
#include "compat/syscall_dispatch.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "platform/platform.h"

#include "compat/net_compat.h"

#if !defined(PS5DROID_PLATFORM_PS5)
#include <sys/stat.h>
#include <unistd.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ps5droid {
namespace compat {

namespace {

struct TimespecView {
    int64_t tv_sec;
    int64_t tv_nsec;
};

struct TimevalView {
    int64_t tv_sec;
    int64_t tv_usec;
};

struct IovecView {
    void* base;
    uint64_t len;
};

void fill_stat_buf(const struct stat& host, StatBuf* out) {
    std::memset(out, 0, sizeof(*out));
    out->st_dev = static_cast<uint64_t>(host.st_dev);
    out->st_ino = static_cast<uint64_t>(host.st_ino);
    out->st_nlink = static_cast<uint64_t>(host.st_nlink);
    out->st_mode = static_cast<uint32_t>(host.st_mode);
    out->st_uid = static_cast<uint32_t>(host.st_uid);
    out->st_gid = static_cast<uint32_t>(host.st_gid);
    out->st_rdev = static_cast<uint64_t>(host.st_rdev);
    out->st_size = static_cast<int64_t>(host.st_size);
    out->st_blksize = static_cast<int64_t>(host.st_blksize);
    out->st_blocks = static_cast<int64_t>(host.st_blocks);
    out->st_atime_sec = static_cast<int64_t>(host.st_atime);
    out->st_mtime_sec = static_cast<int64_t>(host.st_mtime);
    out->st_ctime_sec = static_cast<int64_t>(host.st_ctime);
}

int host_errno_to_linux() {
    return errno;
}

std::string normalize_path(const std::string& in) {
    bool absolute = !in.empty() && in[0] == '/';
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= in.size()) {
        size_t slash = in.find('/', start);
        std::string part =
            in.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty() && part != ".") {
            if (part == "..") {
                if (!parts.empty())
                    parts.pop_back();
            } else {
                parts.push_back(part);
            }
        }
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }

    std::string out = absolute ? "/" : "";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0)
            out += "/";
        out += parts[i];
    }
    if (out.empty())
        return absolute ? "/" : ".";
    return out;
}

} // namespace

SyscallDispatch::SyscallDispatch(CompatMemory* memory, CompatFdTable* fd_table)
    : memory_(memory), fd_table_(fd_table ? fd_table : &default_fd_table_),
      context_id_(0x50534400ull | (platform::monotonic_ns() & 0xffffull)) {
    char cwd[4096];
    if (::getcwd(cwd, sizeof(cwd)) != nullptr)
        guest_cwd_ = normalize_path(cwd);
    else
        guest_cwd_ = "/";

    // Linux-like default resource limits for the single-process context.
    rlimits_[linux_abi::kRlimitCpu] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitFsize] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitData] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitStack] = {8ull * 1024 * 1024, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitCore] = {0, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitRss] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitNproc] = {1024, 4096};
    rlimits_[linux_abi::kRlimitNofile] = {1024, 65536};
    rlimits_[linux_abi::kRlimitMemlock] = {64 * 1024, 64 * 1024};
    rlimits_[linux_abi::kRlimitAs] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitLocks] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
    rlimits_[linux_abi::kRlimitSigpending] = {1024, 1024};
    rlimits_[linux_abi::kRlimitMsgqueue] = {819200, 819200};
    rlimits_[linux_abi::kRlimitNice] = {0, 0};
    rlimits_[linux_abi::kRlimitRtprio] = {0, 0};
    rlimits_[linux_abi::kRlimitRttime] = {linux_abi::kRlimitInfinity, linux_abi::kRlimitInfinity};
}

std::string SyscallDispatch::resolve_path(const char* path) const {
    if (path == nullptr)
        return {};
    std::string p(path);
    if (p.empty() || p[0] != '/')
        p = guest_cwd_ + "/" + p;
    return normalize_path(p);
}

DispatchResult SyscallDispatch::ok(int64_t ret, const char* note) {
    return DispatchResult{ret, 0, true, note};
}

DispatchResult SyscallDispatch::fail(int err, const char* note) {
    return DispatchResult{-1, err, true, note};
}

DispatchResult SyscallDispatch::nosys(const char* note) {
    return DispatchResult{-1, linux_abi::kEnosys, false, note};
}

DispatchResult SyscallDispatch::invoke(int linux_nr, const SyscallArgs& args) {
    using namespace linux_abi;

    switch (linux_nr) {
    case kMmap: {
        uintptr_t hint = static_cast<uintptr_t>(args.a[0]);
        size_t len = static_cast<size_t>(args.a[1]);
        int prot = static_cast<int>(args.a[2]);
        int flags = static_cast<int>(args.a[3]);
        int fd = static_cast<int>(static_cast<int64_t>(args.a[4]));
        int64_t off = static_cast<int64_t>(args.a[5]);
        MapResult r = memory_->mmap(hint, len, prot, flags, fd, off);
        if (r.address == nullptr)
            return fail(r.linux_errno, r.note);
        return ok(reinterpret_cast<int64_t>(r.address), r.note);
    }

    case kMunmap: {
        uintptr_t addr = static_cast<uintptr_t>(args.a[0]);
        size_t len = static_cast<size_t>(args.a[1]);
        MapResult r = memory_->munmap(addr, len);
        if (r.address == nullptr && r.linux_errno != 0)
            return fail(r.linux_errno, r.note);
        return ok(0, r.note);
    }

    case kMprotect: {
        uintptr_t addr = static_cast<uintptr_t>(args.a[0]);
        size_t len = static_cast<size_t>(args.a[1]);
        int prot = static_cast<int>(args.a[2]);
        MapResult r = memory_->mprotect(addr, len, prot);
        if (r.address == nullptr && r.linux_errno != 0)
            return fail(r.linux_errno, r.note);
        return ok(0, r.note);
    }

    case kMremap: {
        uintptr_t addr = static_cast<uintptr_t>(args.a[0]);
        size_t old_len = static_cast<size_t>(args.a[1]);
        size_t new_len = static_cast<size_t>(args.a[2]);
        int flags = static_cast<int>(args.a[3]);
        MapResult r = memory_->mremap(addr, old_len, new_len, flags);
        if (r.address == nullptr)
            return fail(r.linux_errno, r.note);
        return ok(reinterpret_cast<int64_t>(r.address), r.note);
    }

    case kMadvise: {
        uintptr_t addr = static_cast<uintptr_t>(args.a[0]);
        size_t len = static_cast<size_t>(args.a[1]);
        int advice = static_cast<int>(args.a[2]);
        MapResult r = memory_->madvise(addr, len, advice);
        if (r.address == nullptr)
            return fail(r.linux_errno, r.note);
        return ok(0, r.note);
    }

    case kBrk: {
        uintptr_t req = static_cast<uintptr_t>(args.a[0]);
        BrkResult r = memory_->brk(req);
        return ok(static_cast<int64_t>(r.new_break), r.note);
    }

    case kOpen:
    case kOpenat: {
        if (linux_nr == kOpenat) {
            int dirfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
            if (dirfd != kAtFdcwd)
                return fail(kEbadf, "only dirfd == AT_FDCWD is supported");
        }
        const char* path =
            reinterpret_cast<const char*>(linux_nr == kOpenat ? args.a[1] : args.a[0]);
        int flags = static_cast<int>(linux_nr == kOpenat ? args.a[2] : args.a[1]);
        int mode = static_cast<int>(linux_nr == kOpenat ? args.a[3] : args.a[2]);
        if (!path)
            return fail(kEfault, "path is null");
        std::string resolved = resolve_path(path);
        int fd = fd_table_->open_file(resolved, flags, mode);
        if (fd < 0)
            return fail(-fd, "open failed with guest errno");
        return ok(fd, "guest fd allocated (Linux O_* flags)");
    }

    case kClose: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        if (fd_table_->close(fd) != 0)
            return fail(kEbadf, "invalid fd");
        return ok(0, "fd closed");
    }

    case kRead: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* buf = reinterpret_cast<void*>(args.a[1]);
        size_t count = static_cast<size_t>(args.a[2]);
        if (!buf)
            return fail(kEfault, "read buf is null");
        int err = 0;
        int64_t r = fd_table_->read(fd, buf, count, &err);
        if (r < 0)
            return fail(err != 0 ? err : kEbadf, "read failed");
        return ok(r, "fd read ok");
    }

    case kPread64: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* buf = reinterpret_cast<void*>(args.a[1]);
        size_t count = static_cast<size_t>(args.a[2]);
        int64_t off = static_cast<int64_t>(args.a[3]);
        if (!buf)
            return fail(kEfault, "buf is null");
        if (off < 0)
            return fail(kEinval, "negative offset");
        int err = 0;
        int64_t r = fd_table_->pread64(fd, buf, count, off, &err);
        if (r < 0)
            return fail(err != 0 ? err : kEbadf, "pread64 failed");
        return ok(r, "pread64 ok");
    }

    case kWrite: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const void* buf = reinterpret_cast<const void*>(args.a[1]);
        size_t count = static_cast<size_t>(args.a[2]);
        if (buf == nullptr)
            return fail(kEfault, "write buf is null");
        int err = 0;
        int64_t n = fd_table_->write(fd, buf, count, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEbadf, "write failed");
        return ok(n, "stream/fd write ok");
    }

    case kWritev: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const IovecView* iov = reinterpret_cast<const IovecView*>(args.a[1]);
        int iovcnt = static_cast<int>(static_cast<int64_t>(args.a[2]));
        if (iov == nullptr && iovcnt > 0)
            return fail(kEfault, "iovec array is null");
        if (iovcnt < 0)
            return fail(kEinval, "negative iovcnt");
        if (iovcnt > kIovMax)
            return fail(kEinval, "iovcnt exceeds IOV_MAX");
        int64_t total = 0;
        for (int i = 0; i < iovcnt; ++i) {
            if (iov[i].base == nullptr && iov[i].len > 0)
                return fail(kEfault, "iovec base is null");
            int err = 0;
            int64_t n = fd_table_->write(fd, iov[i].base, static_cast<size_t>(iov[i].len), &err);
            if (n < 0) {
                return fail(err != 0 ? err : kEbadf, "writev failed mid-vector");
            }
            total += n;
        }
        return ok(total, "writev ok (guest iovecs are host pointers)");
    }

    case kLseek: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int64_t off = static_cast<int64_t>(args.a[1]);
        int whence = static_cast<int>(args.a[2]);
        if (whence != 0 && whence != 1 && whence != 2)
            return fail(kEinval, "invalid whence");
        int err = 0;
        int64_t pos = fd_table_->lseek(fd, off, whence, &err);
        if (pos < 0)
            return fail(err != 0 ? err : kEbadf, "lseek failed");
        return ok(pos, "lseek ok");
    }

    case kFstat: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        StatBuf* st = reinterpret_cast<StatBuf*>(args.a[1]);
        if (!st)
            return fail(kEfault, "statbuf is null");
        if (!fd_table_->fstat(fd, st))
            return fail(kEbadf, "fstat failed");
        return ok(0, "fstat ok");
    }

    case kStat:
    case kNewfstatat: {
        if (linux_nr == kNewfstatat) {
            int dirfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
            if (dirfd != kAtFdcwd)
                return fail(kEbadf, "only dirfd == AT_FDCWD is supported");
            int flags = static_cast<int>(static_cast<int64_t>(args.a[3]));
            if ((flags & ~kAtSymlinkNofollow) != 0)
                return fail(kEinval, "unsupported newfstatat flags");
        }
        const char* path =
            reinterpret_cast<const char*>(linux_nr == kNewfstatat ? args.a[1] : args.a[0]);
        StatBuf* st = reinterpret_cast<StatBuf*>(linux_nr == kNewfstatat ? args.a[2] : args.a[1]);
        if (!path)
            return fail(kEfault, "path is null");
        if (!st)
            return fail(kEfault, "statbuf is null");
        std::string resolved = resolve_path(path);
        struct stat host_st;
        int rc;
        if (linux_nr == kNewfstatat &&
            (static_cast<int>(static_cast<int64_t>(args.a[3])) & kAtSymlinkNofollow) != 0) {
            rc = ::lstat(resolved.c_str(), &host_st);
        } else {
            rc = ::stat(resolved.c_str(), &host_st);
        }
        if (rc != 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEnoent : he, "path stat failed");
        }
        fill_stat_buf(host_st, st);
        return ok(0, "path stat ok (guest StatBuf layout)");
    }

    case kAccess: {
        const char* path = reinterpret_cast<const char*>(args.a[0]);
        int mode = static_cast<int>(args.a[1]);
        if (!path)
            return fail(kEfault, "path is null");
        if (mode != kFOk && mode != kROk && mode != kWOk && mode != kXOk && mode != (kROk | kWOk) &&
            mode != (kROk | kXOk) && mode != (kWOk | kXOk) && mode != (kROk | kWOk | kXOk))
            return fail(kEinval, "invalid access mode");
        std::string resolved = resolve_path(path);
        if (::access(resolved.c_str(), mode) != 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEaccess : he, "access failed");
        }
        return ok(0, "access ok");
    }

    case kMkdir: {
        const char* path = reinterpret_cast<const char*>(args.a[0]);
        int mode = static_cast<int>(args.a[1]);
        if (!path)
            return fail(kEfault, "path is null");
        std::string resolved = resolve_path(path);
        if (::mkdir(resolved.c_str(), static_cast<mode_t>(mode)) != 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEio : he, "mkdir failed");
        }
        return ok(0, "mkdir ok");
    }

    case kUnlink: {
        const char* path = reinterpret_cast<const char*>(args.a[0]);
        if (!path)
            return fail(kEfault, "path is null");
        std::string resolved = resolve_path(path);
        if (::unlink(resolved.c_str()) != 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEnoent : he, "unlink failed");
        }
        return ok(0, "unlink ok");
    }

    case kReadlink: {
        const char* path = reinterpret_cast<const char*>(args.a[0]);
        char* buf = reinterpret_cast<char*>(args.a[1]);
        size_t bufsiz = static_cast<size_t>(args.a[2]);
        if (!path || !buf)
            return fail(kEfault, "null argument");
        if (bufsiz == 0)
            return fail(kEinval, "bufsiz must be positive");
        std::string resolved = resolve_path(path);
        if (resolved == "/proc/self/exe") {
            const char* self = "ps5droid";
            size_t len = std::strlen(self);
            size_t copy_len = std::min(bufsiz, len);
            std::memcpy(buf, self, copy_len);
            return ok(static_cast<int64_t>(copy_len), "/proc/self/exe simulated link");
        }
        ssize_t rc = ::readlink(resolved.c_str(), buf, bufsiz);
        if (rc < 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEnoent : he, "readlink failed");
        }
        return ok(static_cast<int64_t>(rc), "host readlink ok");
    }

    case kChdir: {
        const char* path = reinterpret_cast<const char*>(args.a[0]);
        if (!path)
            return fail(kEfault, "path is null");
        std::string resolved = resolve_path(path);
        struct stat host_st;
        if (::stat(resolved.c_str(), &host_st) != 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEnoent : he, "chdir path does not exist");
        }
        if (!S_ISDIR(host_st.st_mode))
            return fail(kEnotdir, "chdir target is not a directory");
        guest_cwd_ = resolved;
        return ok(0, "guest cwd updated");
    }

    case kGetcwd: {
        char* buf = reinterpret_cast<char*>(args.a[0]);
        size_t size = static_cast<size_t>(args.a[1]);
        if (buf == nullptr)
            return fail(kEfault, "buffer is null");
        if (size == 0)
            return fail(kEinval, "size must be positive");
        if (size <= guest_cwd_.size())
            return fail(kErange, "cwd does not fit the buffer");
        std::memcpy(buf, guest_cwd_.c_str(), guest_cwd_.size() + 1);
        return ok(static_cast<int64_t>(guest_cwd_.size()), "guest cwd");
    }

    case kGettimeofday: {
        TimevalView* tv = reinterpret_cast<TimevalView*>(args.a[0]);
        if (tv == nullptr)
            return fail(kEfault, "timeval is null");
        uint64_t ns = platform::wallclock_ns();
        tv->tv_sec = static_cast<int64_t>(ns / 1000000000ull);
        tv->tv_usec = static_cast<int64_t>((ns % 1000000000ull) / 1000ull);
        return ok(0, "timeval read");
    }

    case kClockGetres: {
        int clk = static_cast<int>(static_cast<int64_t>(args.a[0]));
        TimespecView* ts = reinterpret_cast<TimespecView*>(args.a[1]);
        if (ts == nullptr)
            return fail(kEfault, "timespec is null");
        if (clk != kClockRealtime && clk != kClockMonotonic)
            return fail(kEinval, "unsupported clock id");
        ts->tv_sec = 0;
        ts->tv_nsec = 1;
        return ok(0, "clock resolution");
    }

    case kGetrandom: {
        void* buf = reinterpret_cast<void*>(args.a[0]);
        size_t buflen = static_cast<size_t>(args.a[1]);
        unsigned int flags = static_cast<unsigned int>(args.a[2]);
        if (buf == nullptr && buflen > 0)
            return fail(kEfault, "buffer is null");
        if (buflen == 0)
            return ok(0, "zero-length request");
        if ((flags & ~(1u | 2u)) != 0)
            return fail(kEinval, "unsupported getrandom flags");
        FILE* ur = fopen("/dev/urandom", "rb");
        if (ur == nullptr)
            return fail(kEagain, "entropy source unavailable");
        size_t got = fread(buf, 1, buflen, ur);
        bool io_err = ferror(ur) != 0;
        fclose(ur);
        if (got != buflen || io_err)
            return fail(kEagain, "entropy source short read");
        return ok(static_cast<int64_t>(got), "entropy from host /dev/urandom");
    }

    case kUname: {
        char* buf = reinterpret_cast<char*>(args.a[0]);
        if (!buf)
            return fail(kEfault, "utsname buf is null");
        std::memset(buf, 0, 65 * 6);
        std::snprintf(buf + 65 * 0, 65, "Linux");
        std::snprintf(buf + 65 * 1, 65, "ps5droid");
        std::snprintf(buf + 65 * 2, 65, "5.10.0-ps5droid");
        std::snprintf(buf + 65 * 3, 65, "#1 PS5Droid Research ABI");
        std::snprintf(buf + 65 * 4, 65, "x86_64");
        std::snprintf(buf + 65 * 5, 65, "localdomain");
        return ok(0, "utsname populated with Linux x86_64 ABI identity");
    }

    case kPrctl: {
        int option = static_cast<int>(args.a[0]);
        if (option == 15 /* PR_SET_NAME */) {
            const char* name = reinterpret_cast<const char*>(args.a[1]);
            if (!name)
                return fail(kEfault, "name is null");
            return ok(0, "thread name set");
        }
        if (option == 16 /* PR_GET_NAME */) {
            char* buf = reinterpret_cast<char*>(args.a[1]);
            if (!buf)
                return fail(kEfault, "buf is null");
            std::snprintf(buf, 16, "ps5droid");
            return ok(0, "thread name returned");
        }
        return fail(kEinval, "unsupported prctl option");
    }

    case kPipe2: {
        int* pipefds = reinterpret_cast<int*>(args.a[0]);
        int flags = static_cast<int>(args.a[1]);
        if (!pipefds)
            return fail(kEfault, "pipefd pointer is null");
        int rc = fd_table_->create_pipe(pipefds, flags);
        if (rc < 0)
            return fail(-rc, "pipe2 creation failed");
        return ok(0, "guest pipe fds allocated");
    }

    case kDup: {
        int oldfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int newfd = fd_table_->dup(oldfd);
        if (newfd < 0)
            return fail(kEbadf, "dup failed");
        return ok(newfd, "dup ok");
    }

    case kDup2: {
        int oldfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int newfd = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int res = fd_table_->dup2(oldfd, newfd);
        if (res < 0)
            return fail(kEbadf, "dup2 failed");
        return ok(res, "dup2 ok");
    }

    case kDup3: {
        int oldfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int newfd = static_cast<int>(static_cast<int64_t>(args.a[1]));
        if (oldfd == newfd)
            return fail(kEinval, "dup3 requires oldfd != newfd");
        int res = fd_table_->dup2(oldfd, newfd);
        if (res < 0)
            return fail(kEbadf, "dup3 failed");
        return ok(res, "dup3 ok");
    }

    case kEpollCreate1: {
        int fd = fd_table_->create_epoll();
        if (fd < 0)
            return fail(kEnomem, "epoll_create1 failed");
        return ok(fd, "epoll instance created");
    }

    case kEpollCtl: {
        int epfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int op = static_cast<int>(args.a[1]);
        int target_fd = static_cast<int>(args.a[2]);
        const EpollEvent* event = reinterpret_cast<const EpollEvent*>(args.a[3]);
        int rc = fd_table_->epoll_ctl(epfd, op, target_fd, event);
        if (rc != 0) {
            int err = rc < 0 ? -rc : kEinval;
            return fail(err, "epoll_ctl failed");
        }
        return ok(0, "epoll_ctl ok");
    }

    case kEpollWait: {
        int epfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        EpollEvent* events = reinterpret_cast<EpollEvent*>(args.a[1]);
        int maxevents = static_cast<int>(args.a[2]);
        int timeout = static_cast<int>(args.a[3]);
        int n = fd_table_->epoll_wait(epfd, events, maxevents, timeout);
        if (n < 0)
            return fail(kEinval, "epoll_wait failed");
        return ok(n, n > 0 ? "ready entries reported" : "timed out without readiness");
    }

    case kEventfd2: {
        uint64_t initval = args.a[0];
        int flags = static_cast<int>(args.a[1]);
        int fd = fd_table_->create_eventfd(initval, flags);
        if (fd < 0)
            return fail(-fd, "eventfd creation failed");
        return ok(fd, "eventfd created");
    }

    // -----------------------------------------------------------------------
    // Sockets (v1.0.8): real host sockets behind guest descriptors.
    // -----------------------------------------------------------------------
    case kSocket: {
        int domain = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int type = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int protocol = static_cast<int>(static_cast<int64_t>(args.a[2]));
        int fd = net::create_guest_socket(fd_table_, domain, type, protocol);
        if (fd < 0)
            return fail(-fd, "socket creation failed");
        return ok(fd, "guest socket fd allocated");
    }

    case kSocketpair: {
        int domain = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int type = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int protocol = static_cast<int>(static_cast<int64_t>(args.a[2]));
        int* sv = reinterpret_cast<int*>(args.a[3]);
        if (!sv)
            return fail(kEfault, "socketpair vector is null");
        int rc = net::create_guest_socketpair(fd_table_, domain, type, protocol, sv);
        if (rc < 0)
            return fail(-rc, "socketpair creation failed");
        return ok(0, "guest socket pair allocated");
    }

    case kBind:
    case kConnect: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const void* addr = reinterpret_cast<const void*>(args.a[1]);
        uint32_t len = static_cast<uint32_t>(args.a[2]);
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        if (!addr)
            return fail(kEfault, "sockaddr is null");
        int err = 0;
        int rc =
            (linux_nr == kBind) ? entry->bind(addr, len, &err) : entry->connect(addr, len, &err);
        if (rc != 0)
            return fail(err != 0 ? err : kEnotsock, "socket operation failed");
        return ok(0, linux_nr == kBind ? "bind ok" : "connect ok");
    }

    case kListen: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int backlog = static_cast<int>(static_cast<int64_t>(args.a[1]));
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        if (entry->listen(backlog, &err) != 0)
            return fail(err != 0 ? err : kEnotsock, "listen failed");
        return ok(0, "listen ok");
    }

    case kAccept:
    case kAccept4: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* addr = reinterpret_cast<void*>(args.a[1]);
        uint32_t* addrlen = reinterpret_cast<uint32_t*>(args.a[2]);
        int flags = (linux_nr == kAccept4) ? static_cast<int>(static_cast<int64_t>(args.a[3])) : 0;
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        if (addr != nullptr && addrlen == nullptr)
            return fail(kEfault, "accept address length is null");
        std::shared_ptr<FdEntry> accepted;
        int err = 0;
        int newfd = entry->accept(addr, addrlen, flags, &accepted, &err);
        if (newfd < 0)
            return fail(err != 0 ? err : kEnotsock, "accept failed");
        return ok(newfd, "accepted connection installed as a guest fd");
    }

    case kSendto: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const void* buf = reinterpret_cast<const void*>(args.a[1]);
        size_t len = static_cast<size_t>(args.a[2]);
        int flags = static_cast<int>(static_cast<int64_t>(args.a[3]));
        const void* addr = reinterpret_cast<const void*>(args.a[4]);
        uint32_t addr_len = static_cast<uint32_t>(args.a[5]);
        if (buf == nullptr && len > 0)
            return fail(kEfault, "send buffer is null");
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        int64_t n = entry->sendto(buf, len, flags, addr, addr_len, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEnotsock, "sendto failed");
        return ok(n, "sendto ok");
    }

    case kRecvfrom: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* buf = reinterpret_cast<void*>(args.a[1]);
        size_t len = static_cast<size_t>(args.a[2]);
        int flags = static_cast<int>(static_cast<int64_t>(args.a[3]));
        void* addr = reinterpret_cast<void*>(args.a[4]);
        uint32_t* addr_len = reinterpret_cast<uint32_t*>(args.a[5]);
        if (buf == nullptr && len > 0)
            return fail(kEfault, "receive buffer is null");
        if (addr != nullptr && addr_len == nullptr)
            return fail(kEfault, "receive address length is null");
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        int64_t n = entry->recvfrom(buf, len, flags, addr, addr_len, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEnotsock, "recvfrom failed");
        return ok(n, "recvfrom ok");
    }

    case kSendmsg: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const void* msg = reinterpret_cast<const void*>(args.a[1]);
        int flags = static_cast<int>(static_cast<int64_t>(args.a[2]));
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        int64_t n = entry->sendmsg(msg, flags, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEnotsock, "sendmsg failed");
        return ok(n, "sendmsg ok");
    }

    case kRecvmsg: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* msg = reinterpret_cast<void*>(args.a[1]);
        int flags = static_cast<int>(static_cast<int64_t>(args.a[2]));
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        int64_t n = entry->recvmsg(msg, flags, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEnotsock, "recvmsg failed");
        return ok(n, "recvmsg ok");
    }

    case kShutdown: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int how = static_cast<int>(static_cast<int64_t>(args.a[1]));
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        if (entry->shutdown(how, &err) != 0)
            return fail(err != 0 ? err : kEnotsock, "shutdown failed");
        return ok(0, "shutdown ok");
    }

    case kGetsockopt: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int level = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int optname = static_cast<int>(static_cast<int64_t>(args.a[2]));
        void* val = reinterpret_cast<void*>(args.a[3]);
        uint32_t* len = reinterpret_cast<uint32_t*>(args.a[4]);
        if (!len)
            return fail(kEfault, "option length is null");
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        if (entry->getsockopt(level, optname, val, len, &err) != 0)
            return fail(err != 0 ? err : kEnotsock, "getsockopt failed");
        return ok(0, "getsockopt ok");
    }

    case kSetsockopt: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int level = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int optname = static_cast<int>(static_cast<int64_t>(args.a[2]));
        const void* val = reinterpret_cast<const void*>(args.a[3]);
        uint32_t len = static_cast<uint32_t>(args.a[4]);
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        if (entry->setsockopt(level, optname, val, len, &err) != 0)
            return fail(err != 0 ? err : kEnotsock, "setsockopt failed");
        return ok(0, "setsockopt ok");
    }

    case kGetsockname:
    case kGetpeername: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* addr = reinterpret_cast<void*>(args.a[1]);
        uint32_t* len = reinterpret_cast<uint32_t*>(args.a[2]);
        if (!addr || !len)
            return fail(kEfault, "address or length is null");
        auto entry = fd_table_->get(fd);
        if (!entry)
            return fail(kEbadf, "invalid fd");
        int err = 0;
        int rc = (linux_nr == kGetsockname) ? entry->getsockname(addr, len, &err)
                                            : entry->getpeername(addr, len, &err);
        if (rc != 0)
            return fail(err != 0 ? err : kEnotsock, "socket name query failed");
        return ok(0, linux_nr == kGetsockname ? "getsockname ok" : "getpeername ok");
    }

    case kPoll: {
        PollFd* fds = reinterpret_cast<PollFd*>(args.a[0]);
        int nfds = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int timeout_ms = static_cast<int>(static_cast<int64_t>(args.a[2]));
        int err = 0;
        int n = fd_table_->poll(fds, nfds, timeout_ms, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEinval, "poll failed");
        return ok(n, n > 0 ? "ready descriptors reported" : "poll timed out");
    }

    case kEventfd: {
        // The legacy eventfd syscall has no flags argument.
        uint64_t initval = args.a[0];
        int fd = fd_table_->create_eventfd(initval, 0);
        if (fd < 0)
            return fail(-fd, "eventfd creation failed");
        return ok(fd, "eventfd created");
    }

    case kEpollCreate: {
        int size = static_cast<int>(static_cast<int64_t>(args.a[0]));
        if (size <= 0)
            return fail(kEinval, "epoll_create size must be positive");
        int fd = fd_table_->create_epoll();
        if (fd < 0)
            return fail(-fd, "epoll_create failed");
        return ok(fd, "epoll instance created");
    }

    case kCloseRange: {
        uint32_t first = static_cast<uint32_t>(args.a[0]);
        uint32_t last = static_cast<uint32_t>(args.a[1]);
        int flags = static_cast<int>(args.a[2]);
        if (first > last)
            return fail(kEinval, "close_range requires first <= last");
        if ((flags & ~(2 /*UNSHARE*/ | 4 /*CLOEXEC*/)) != 0)
            return fail(kEinval, "unsupported close_range flags");
        if (last > 65535)
            last = 65535;
        if ((flags & 4) != 0) {
            for (uint32_t fd = first; fd <= last; ++fd) {
                auto entry = fd_table_->get(static_cast<int>(fd));
                if (entry)
                    fd_table_->fcntl(static_cast<int>(fd), kFSetfd, kFdCloexec);
            }
            return ok(0, "close_range set FD_CLOEXEC");
        }
        for (uint32_t fd = first; fd <= last; ++fd)
            fd_table_->close(static_cast<int>(fd));
        return ok(0, "close_range closed guest descriptors");
    }

    // -----------------------------------------------------------------------
    // Resource limits and scheduler state.
    // -----------------------------------------------------------------------
    case kGetrlimit: {
        int resource = static_cast<int>(static_cast<int64_t>(args.a[0]));
        KernelRlimit* out = reinterpret_cast<KernelRlimit*>(args.a[1]);
        if (resource < 0 || resource >= 16)
            return fail(kEinval, "invalid resource");
        if (!out)
            return fail(kEfault, "rlimit pointer is null");
        *out = rlimits_[static_cast<size_t>(resource)];
        return ok(0, "resource limit reported");
    }

    case kSetrlimit: {
        int resource = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const KernelRlimit* in = reinterpret_cast<const KernelRlimit*>(args.a[1]);
        if (resource < 0 || resource >= 16)
            return fail(kEinval, "invalid resource");
        if (!in)
            return fail(kEfault, "rlimit pointer is null");
        if (in->cur > in->max)
            return fail(kEinval, "rlimit cur exceeds max");
        if (in->max > rlimits_[static_cast<size_t>(resource)].max)
            return fail(kEperm, "raising a hard limit requires privilege");
        if (resource == kRlimitNofile && (in->cur > 65536 || in->max > 65536))
            return fail(kEperm, "RLIMIT_NOFILE exceeds the guest table ceiling");
        rlimits_[static_cast<size_t>(resource)] = *in;
        return ok(0, "resource limit stored");
    }

    case kPrlimit64: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int resource = static_cast<int>(static_cast<int64_t>(args.a[1]));
        const KernelRlimit* in = reinterpret_cast<const KernelRlimit*>(args.a[2]);
        KernelRlimit* out = reinterpret_cast<KernelRlimit*>(args.a[3]);
        if (pid != 0 && static_cast<uint64_t>(pid) != context_id_)
            return fail(kEsrch, "no such process in the single-process model");
        if (resource < 0 || resource >= 16)
            return fail(kEinval, "invalid resource");
        if (in) {
            if (in->cur > in->max)
                return fail(kEinval, "rlimit cur exceeds max");
            if (in->max > rlimits_[static_cast<size_t>(resource)].max)
                return fail(kEperm, "raising a hard limit requires privilege");
            if (resource == kRlimitNofile && (in->cur > 65536 || in->max > 65536))
                return fail(kEperm, "RLIMIT_NOFILE exceeds the guest table ceiling");
            rlimits_[static_cast<size_t>(resource)] = *in;
        }
        if (out)
            *out = rlimits_[static_cast<size_t>(resource)];
        return ok(0, "prlimit64 ok");
    }

    case kGetcpu: {
        unsigned* cpu = reinterpret_cast<unsigned*>(args.a[0]);
        unsigned* node = reinterpret_cast<unsigned*>(args.a[1]);
        if (cpu)
            *cpu = 0;
        if (node)
            *node = 0;
        return ok(0, "single-CPU model reports cpu 0 / node 0");
    }

    case kSchedGetscheduler: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        if (pid != 0 && static_cast<uint64_t>(pid) != context_id_)
            return fail(kEsrch, "no such process in the single-process model");
        return ok(sched_policy_, "scheduler policy reported");
    }

    case kSchedSetscheduler:
    case kSchedSetparam: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        if (pid != 0 && static_cast<uint64_t>(pid) != context_id_)
            return fail(kEsrch, "no such process in the single-process model");
        int policy = sched_policy_;
        const int* priority_ptr;
        if (linux_nr == kSchedSetscheduler) {
            policy = static_cast<int>(static_cast<int64_t>(args.a[1]));
            priority_ptr = reinterpret_cast<const int*>(args.a[2]);
        } else {
            priority_ptr = reinterpret_cast<const int*>(args.a[1]);
        }
        if (policy != kSchedOther && policy != kSchedFifo && policy != kSchedRr &&
            policy != kSchedBatch && policy != kSchedIdle)
            return fail(kEinval, "unsupported scheduler policy");
        if (!priority_ptr)
            return fail(kEfault, "sched_param is null");
        int priority = *priority_ptr;
        if (policy == kSchedFifo || policy == kSchedRr) {
            if (priority < 1 || priority > 99)
                return fail(kEinval, "realtime priority must be 1..99");
        } else if (priority != 0) {
            return fail(kEinval, "priority must be 0 for this policy");
        }
        sched_policy_ = policy;
        sched_priority_ = priority;
        return ok(0, "scheduler state stored");
    }

    case kSchedGetparam: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int* priority = reinterpret_cast<int*>(args.a[1]);
        if (pid != 0 && static_cast<uint64_t>(pid) != context_id_)
            return fail(kEsrch, "no such process in the single-process model");
        if (!priority)
            return fail(kEfault, "sched_param is null");
        *priority = sched_priority_;
        return ok(0, "scheduler priority reported");
    }

    case kSchedGetPriorityMax:
    case kSchedGetPriorityMin: {
        int policy = static_cast<int>(static_cast<int64_t>(args.a[0]));
        if (policy != kSchedOther && policy != kSchedFifo && policy != kSchedRr &&
            policy != kSchedBatch && policy != kSchedIdle)
            return fail(kEinval, "unsupported scheduler policy");
        bool realtime = (policy == kSchedFifo || policy == kSchedRr);
        int value = 0;
        if (realtime)
            value = (linux_nr == kSchedGetPriorityMax) ? 99 : 1;
        return ok(value, "scheduler priority bound reported");
    }

    // -----------------------------------------------------------------------
    // Signal foundations: dispositions/masks/pending are recorded and
    // validated; asynchronous delivery is explicitly not implemented.
    // -----------------------------------------------------------------------
    case kRtSigaction: {
        int signum = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const KernelSigaction* act = reinterpret_cast<const KernelSigaction*>(args.a[1]);
        KernelSigaction* oldact = reinterpret_cast<KernelSigaction*>(args.a[2]);
        size_t sigsetsize = static_cast<size_t>(args.a[3]);
        if (sigsetsize != sizeof(uint64_t))
            return fail(kEinval, "rt_sigaction requires an 8-byte sigset");
        if (signum <= 0 || signum > kNsig)
            return fail(kEinval, "invalid signal number");
        if (act && (signum == kSigkill || signum == kSigstop))
            return fail(kEinval, "SIGKILL/SIGSTOP cannot be caught");
        if (!act && !oldact)
            return fail(kEfault, "both sigaction pointers are null");
        if (oldact)
            *oldact = sig_actions_[static_cast<size_t>(signum)];
        if (act)
            sig_actions_[static_cast<size_t>(signum)] = *act;
        return ok(0, "signal disposition recorded (delivery not implemented)");
    }

    case kRtSigprocmask: {
        int how = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const uint64_t* set = reinterpret_cast<const uint64_t*>(args.a[1]);
        uint64_t* oldset = reinterpret_cast<uint64_t*>(args.a[2]);
        size_t sigsetsize = static_cast<size_t>(args.a[3]);
        if (sigsetsize != sizeof(uint64_t))
            return fail(kEinval, "rt_sigprocmask requires an 8-byte sigset");
        if (how != kSigblock && how != kSigunblock && how != kSigmaskSet)
            return fail(kEinval, "invalid rt_sigprocmask how value");
        if (oldset)
            *oldset = sig_blocked_;
        if (set) {
            uint64_t mask = *set & ~((1ull << (kSigkill - 1)) | (1ull << (kSigstop - 1)));
            if (how == kSigblock)
                sig_blocked_ |= mask;
            else if (how == kSigunblock)
                sig_blocked_ &= ~mask;
            else
                sig_blocked_ = mask;
        }
        return ok(0, "blocked signal mask updated (delivery not implemented)");
    }

    case kRtSigpending: {
        uint64_t* set = reinterpret_cast<uint64_t*>(args.a[0]);
        size_t sigsetsize = static_cast<size_t>(args.a[1]);
        if (sigsetsize != sizeof(uint64_t))
            return fail(kEinval, "rt_sigpending requires an 8-byte sigset");
        if (!set)
            return fail(kEfault, "sigset pointer is null");
        *set = sig_pending_;
        return ok(0, "pending signal set reported");
    }

    case kKill: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int sig = static_cast<int>(static_cast<int64_t>(args.a[1]));
        if (sig < 0 || sig > kNsig)
            return fail(kEinval, "invalid signal number");
        bool self = (pid == 0 || pid == -1 || static_cast<uint64_t>(pid) == context_id_);
        if (!self)
            return fail(kEsrch, "no such process in the single-process model");
        if (sig == 0)
            return ok(0, "signal 0 existence check ok");
        sig_pending_ |= (1ull << (sig - 1));
        return ok(0, "signal recorded pending (asynchronous delivery not implemented)");
    }

    case kTgkill: {
        int tgid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int tid = static_cast<int>(static_cast<int64_t>(args.a[1]));
        int sig = static_cast<int>(static_cast<int64_t>(args.a[2]));
        if (sig < 0 || sig > kNsig)
            return fail(kEinval, "invalid signal number");
        if (tgid != 0 && static_cast<uint64_t>(tgid) != context_id_)
            return fail(kEsrch, "no such thread group");
        if (tid != 0 && static_cast<uint32_t>(tid) != platform::current_thread_id())
            return fail(kEsrch, "no such thread in the emulation context");
        if (sig == 0)
            return ok(0, "signal 0 existence check ok");
        sig_pending_ |= (1ull << (sig - 1));
        return ok(0, "thread signal recorded pending (delivery not implemented)");
    }

    case kSigaltstack: {
        const KernelSigaltstack* ss = reinterpret_cast<const KernelSigaltstack*>(args.a[0]);
        KernelSigaltstack* old_ss = reinterpret_cast<KernelSigaltstack*>(args.a[1]);
        if (!ss && !old_ss)
            return fail(kEfault, "both stack_t pointers are null");
        if (old_ss) {
            if (altstack_valid_)
                *old_ss = altstack_;
            else
                *old_ss = KernelSigaltstack{0, 0, kSsDisable, 0};
        }
        if (ss) {
            uint32_t flags = static_cast<uint32_t>(ss->flags);
            if ((flags & ~(kSsOnstack | kSsDisable | kSsAutodisarm)) != 0)
                return fail(kEinval, "invalid sigaltstack flags");
            if ((flags & kSsDisable) != 0) {
                altstack_valid_ = false;
                altstack_ = KernelSigaltstack{};
            } else {
                if (ss->size < kMinSigStkSz)
                    return fail(kEnomem, "alternate stack is smaller than MINSIGSTKSZ");
                if (ss->sp == 0)
                    return fail(kEfault, "alternate stack pointer is null");
                altstack_ = *ss;
                altstack_.flags = static_cast<int32_t>(flags & ~kSsOnstack);
                altstack_valid_ = true;
            }
        }
        return ok(0, "alternate signal stack recorded (never entered)");
    }

    case kGetpid:
        return ok(static_cast<int64_t>(context_id_), "single-process emulation context id");

    case kGettid:
        return ok(static_cast<int64_t>(platform::current_thread_id()), "platform thread id");

    case kGetuid:
    case kGetgid:
    case kGeteuid:
    case kGetegid:
        return ok(1000, "single-process guest identity (UID/GID 1000)");

    case kGetppid:
        return ok(1, "single-process parent identity (PPID 1)");

    case kSetTidAddress: {
        return ok(static_cast<int64_t>(platform::current_thread_id()), "set_tid_address ok");
    }

    case kPersonality: {
        unsigned long persona = static_cast<unsigned long>(args.a[0]);
        if (persona == 0xfffffffful)
            return ok(kPerLinux, "current persona is PER_LINUX");
        if (persona != kPerLinux)
            return fail(kEinval, "only PER_LINUX persona is supported");
        return ok(kPerLinux, "previous persona was PER_LINUX");
    }

    case kArchPrctl: {
        int code = static_cast<int>(args.a[0]);
        uint64_t addr = args.a[1];
        if (code == kArchSetFs) {
            fs_base_ = addr;
            return ok(0, "ARCH_SET_FS value recorded (no real TLS switch)");
        }
        if (code == kArchSetGs) {
            gs_base_ = addr;
            return ok(0, "ARCH_SET_GS value recorded (no real TLS switch)");
        }
        if (code == kArchGetFs || code == kArchGetGs) {
            if (addr == 0)
                return fail(kEfault, "arch_prctl result pointer is null");
            *reinterpret_cast<uint64_t*>(addr) = code == kArchGetFs ? fs_base_ : gs_base_;
            return ok(0, "arch_prctl base value returned");
        }
        return fail(kEinval, "unsupported arch_prctl code");
    }

    case kSchedSetaffinity: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        size_t len = static_cast<size_t>(args.a[1]);
        const void* mask = reinterpret_cast<const void*>(args.a[2]);
        if (pid != 0 && static_cast<uint64_t>(pid) != context_id_)
            return fail(kEsrch, "no such process in the single-process model");
        if (len < sizeof(uint64_t))
            return fail(kEinval, "affinity mask is smaller than one CPU word");
        if (!mask)
            return fail(kEfault, "affinity mask is null");
        bool any = false;
        const uint8_t* bytes = static_cast<const uint8_t*>(mask);
        for (size_t i = 0; i < len; ++i)
            any = any || bytes[i] != 0;
        if (!any)
            return fail(kEinval, "affinity mask selects no CPU");
        return ok(0, "single-CPU affinity accepted");
    }

    case kSchedGetaffinity: {
        int pid = static_cast<int>(static_cast<int64_t>(args.a[0]));
        size_t len = static_cast<size_t>(args.a[1]);
        void* mask = reinterpret_cast<void*>(args.a[2]);
        if (pid != 0 && static_cast<uint64_t>(pid) != context_id_)
            return fail(kEsrch, "no such process in the single-process model");
        if (len < sizeof(uint64_t))
            return fail(kEinval, "affinity mask is smaller than one CPU word");
        if (!mask)
            return fail(kEfault, "affinity mask is null");
        std::memset(mask, 0, len);
        *static_cast<uint64_t*>(mask) = 1; // CPU 0
        return ok(0, "affinity mask reports CPU 0");
    }

    case kSetRobustList: {
        robust_list_ = args.a[0];
        robust_list_len_ = static_cast<size_t>(args.a[1]);
        return ok(0, "robust futex list registered (processing not modeled)");
    }

    case kWait4: {
        return fail(kEchild, "no child processes exist in the emulation model");
    }

    case kExit: {
        stop_requested_ = true;
        return ok(0, "thread exit requested");
    }

    case kFsync: {
        if (!fd_table_)
            return fail(kEbadf, "no fd table");
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int err = 0;
        int rc = fd_table_->fsync(fd, &err);
        if (rc < 0)
            return fail(err != 0 ? err : kEbadf, "fsync failed");
        return ok(0, "fsync ok");
    }

    case kFcntl: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int cmd = static_cast<int>(args.a[1]);
        uint64_t arg = args.a[2];
        int rc = fd_table_->fcntl(fd, cmd, arg);
        if (rc < 0)
            return fail(-rc, "fcntl failed");
        return ok(rc, "fcntl ok");
    }

    case kFlock: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int op = static_cast<int>(args.a[1]);
        int err = 0;
        if (fd_table_->flock(fd, op, &err) != 0)
            return fail(err != 0 ? err : kEbadf, "flock failed");
        return ok(0, "flock ok");
    }

    case kGetdents64: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        void* buf = reinterpret_cast<void*>(args.a[1]);
        size_t count = static_cast<size_t>(args.a[2]);
        int err = 0;
        int64_t n = fd_table_->getdents64(fd, buf, count, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEbadf, "getdents64 failed");
        return ok(n, "directory entries emitted");
    }

    case kIoctl: {
        int fd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        unsigned long request = static_cast<unsigned long>(args.a[1]);
        void* arg = reinterpret_cast<void*>(args.a[2]);
        int err = 0;
        if (fd_table_->ioctl(fd, request, arg, &err) != 0)
            return fail(err != 0 ? err : kEnotty, "ioctl failed");
        return ok(0, "ioctl ok");
    }

    case kPpoll: {
        PollFd* fds = reinterpret_cast<PollFd*>(args.a[0]);
        int nfds = static_cast<int>(static_cast<int64_t>(args.a[1]));
        const TimespecView* timeout = reinterpret_cast<const TimespecView*>(args.a[2]);
        int timeout_ms = -1;
        if (timeout != nullptr) {
            if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 || timeout->tv_nsec > 999999999)
                return fail(kEinval, "invalid ppoll timespec");
            uint64_t ns = static_cast<uint64_t>(timeout->tv_sec) * 1000000000ull +
                          static_cast<uint64_t>(timeout->tv_nsec);
            timeout_ms = static_cast<int>((ns + 999999ull) / 1000000ull);
        }
        int err = 0;
        int n = fd_table_->poll(fds, nfds, timeout_ms, &err);
        if (n < 0)
            return fail(err != 0 ? err : kEinval, "ppoll failed");
        return ok(n, n > 0 ? "ready descriptors reported" : "ppoll timed out");
    }

    case kMemfdCreate: {
        const char* name = reinterpret_cast<const char*>(args.a[0]);
        int flags = static_cast<int>(args.a[1]);
        if (!name)
            return fail(kEfault, "memfd name is null");
        int fd = fd_table_->create_memfd(name, flags);
        if (fd < 0)
            return fail(-fd, "memfd_create failed");
        return ok(fd, "in-process memory file created");
    }

    case kUnlinkat: {
        int dirfd = static_cast<int>(static_cast<int64_t>(args.a[0]));
        const char* path = reinterpret_cast<const char*>(args.a[1]);
        int flags = static_cast<int>(args.a[2]);
        if (dirfd != kAtFdcwd)
            return fail(kEbadf, "only dirfd == AT_FDCWD is supported");
        if (!path)
            return fail(kEfault, "path is null");
        if ((flags & ~kAtRemovedir) != 0)
            return fail(kEinval, "unsupported unlinkat flags");

        std::string resolved = resolve_path(path);
        int rc;
        if ((flags & kAtRemovedir) != 0) {
            rc = ::rmdir(resolved.c_str());
        } else {
            rc = ::unlink(resolved.c_str());
        }
        if (rc != 0) {
            int he = host_errno_to_linux();
            return fail(he == 0 ? kEnoent : he, "unlinkat failed");
        }
        return ok(0, "unlinkat ok");
    }

    case kClockGettime: {
        int clk = static_cast<int>(static_cast<int64_t>(args.a[0]));
        TimespecView* ts = reinterpret_cast<TimespecView*>(args.a[1]);
        if (ts == nullptr)
            return fail(kEfault, "timespec is null");
        uint64_t ns;
        if (clk == kClockRealtime) {
            ns = platform::wallclock_ns();
        } else if (clk == kClockMonotonic) {
            ns = platform::monotonic_ns();
        } else {
            return fail(kEinval, "unsupported clock id");
        }
        ts->tv_sec = static_cast<int64_t>(ns / 1000000000ull);
        ts->tv_nsec = static_cast<int64_t>(ns % 1000000000ull);
        return ok(0, "clock read");
    }

    case kNanosleep: {
        const TimespecView* req = reinterpret_cast<const TimespecView*>(args.a[0]);
        TimespecView* rem = reinterpret_cast<TimespecView*>(args.a[1]);
        if (req == nullptr)
            return fail(kEfault, "timespec is null");
        if (req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec > 999999999) {
            return fail(kEinval, "invalid timespec");
        }
        platform::sleep_ns(static_cast<uint64_t>(req->tv_sec) * 1000000000ull +
                           static_cast<uint64_t>(req->tv_nsec));
        if (rem != nullptr) {
            rem->tv_sec = 0;
            rem->tv_nsec = 0;
        }
        return ok(0, "slept");
    }

    case kClockNanosleep: {
        int clk = static_cast<int>(static_cast<int64_t>(args.a[0]));
        int flags = static_cast<int>(args.a[1]);
        const TimespecView* req = reinterpret_cast<const TimespecView*>(args.a[2]);
        TimespecView* rem = reinterpret_cast<TimespecView*>(args.a[3]);
        if (req == nullptr)
            return fail(kEfault, "timespec is null");
        if (clk != kClockRealtime && clk != kClockMonotonic)
            return fail(kEinval, "unsupported clock id for clock_nanosleep");
        if (req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec > 999999999)
            return fail(kEinval, "invalid timespec");

        uint64_t req_ns = static_cast<uint64_t>(req->tv_sec) * 1000000000ull +
                          static_cast<uint64_t>(req->tv_nsec);
        if (flags & 1 /* TIMER_ABSTIME */) {
            uint64_t now_ns =
                (clk == kClockRealtime) ? platform::wallclock_ns() : platform::monotonic_ns();
            if (req_ns > now_ns) {
                platform::sleep_ns(req_ns - now_ns);
            }
        } else {
            platform::sleep_ns(req_ns);
        }
        if (rem != nullptr) {
            rem->tv_sec = 0;
            rem->tv_nsec = 0;
        }
        return ok(0, "clock_nanosleep ok");
    }

    case kSchedYield:
        platform::yield_thread();
        return ok(0, "yielded");

    case kFutex: {
        uint32_t* uaddr = reinterpret_cast<uint32_t*>(args.a[0]);
        uint32_t op = static_cast<uint32_t>(args.a[1]);
        uint32_t val = static_cast<uint32_t>(args.a[2]);
        if (uaddr == nullptr)
            return fail(kEfault, "uaddr is null");
        uint32_t base = op & ~kFutexPrivateFlag;
        bool priv = (op & kFutexPrivateFlag) != 0;
        if (base == kFutexWait && priv) {
            int r = platform::Futex().wait(uaddr, val);
            return ok(r, r == 0 ? "woke" : "EWOULDBLOCK");
        }
        if (base == kFutexWake && priv) {
            int r = platform::Futex().wake(uaddr, val);
            return ok(r, "waiters woken");
        }
        return fail(kEinval, "only FUTEX_WAIT/WAKE with PRIVATE flag supported");
    }

    case kExitGroup:
        stop_requested_ = true;
        return ok(0, "context stop requested");

    default:
        break;
    }

    for (int i = 0; i < linux_abi::kSyscallTableSize; ++i) {
        if (linux_abi::kSyscallTable[i].number == linux_nr) {
            return nosys(linux_abi::kSyscallTable[i].note);
        }
    }
    return nosys("unknown Linux syscall number for x86_64");
}

std::vector<SyscallDispatch::MatrixEntry> SyscallDispatch::matrix() const {
    std::vector<MatrixEntry> out;
    for (int i = 0; i < linux_abi::kSyscallTableSize; ++i) {
        const auto& e = linux_abi::kSyscallTable[i];
        out.push_back(MatrixEntry{e.number, e.name, e.support, e.note});
    }
    return out;
}

} // namespace compat
} // namespace ps5droid
