// PS5Droid - Linux ABI tables (see linux_abi.h for sources and rules).
#include "compat/linux_abi.h"

#include <cstddef>

namespace ps5droid {
namespace linux_abi {

const SyscallInfo kSyscallTable[] = {
    // --- emulated, real in-process behavior -------------------------------
    {kWrite, "write", kEmulated, "fd 1/2 passthrough to the process streams"},
    {kMmap, "mmap", kEmulated, "anonymous MAP_PRIVATE mappings only (arena-backed)"},
    {kMunmap, "munmap", kPartial,
     "whole-mapping release only; partial interior ranges return EINVAL"},
    {kMprotect, "mprotect", kPartial,
     "R/W adjustments honored; PROT_EXEC is accepted but not granted "
     "(no JIT path yet)"},
    {kBrk, "brk", kEmulated, "heap over an internal anonymous arena"},
    {kSchedYield, "sched_yield", kEmulated, "maps to platform yield"},
    {kNanosleep, "nanosleep", kEmulated, "maps to platform sleep"},
    {kGetpid, "getpid", kEmulated, "single-process model: returns the emulation context id"},
    {kGettid, "gettid", kEmulated, "maps to the platform thread id"},
    {kClockGettime, "clock_gettime", kEmulated,
     "CLOCK_MONOTONIC / CLOCK_REALTIME from platform clocks"},
    {kFutex, "futex", kPartial, "FUTEX_WAIT/WAKE with PRIVATE flag only, registry-based"},
    {kExitGroup, "exit_group", kEmulated, "flags the emulation context as stopping"},

    // --- guest fd table & stream / file operations ------------------------
    {kRead, "read", kEmulated, "reads from simulated guest fds"},
    {kOpen, "open", kEmulated,
     "opens files into in-process guest fd table (Linux O_* flag values)"},
    {kClose, "close", kEmulated, "closes guest fds"},
    {kFstat, "fstat", kEmulated, "fstat on guest fds"},
    {kLseek, "lseek", kEmulated, "lseek on simulated guest fds"},
    {kPread64, "pread64", kEmulated, "positioned read on guest fds; does not move the offset"},
    {kDup, "dup", kEmulated, "duplicates guest fds to the lowest free slot"},
    {kDup2, "dup2", kEmulated, "duplicates guest fds to target index"},
    {kEpollWait, "epoll_wait", kEmulated,
     "readiness-based wait over in-process epoll instances (eventfd counters)"},
    {kEpollCtl, "epoll_ctl", kEmulated,
     "ADD/DEL/MOD with Linux EEXIST/ENOENT semantics on in-process instances"},
    {kOpenat, "openat", kEmulated,
     "openat routed to guest fd table; only dirfd == AT_FDCWD is accepted"},
    {kEventfd2, "eventfd2", kEmulated,
     "eventfd counter with EFD_SEMAPHORE/overflow semantics in fd table"},
    {kEpollCreate1, "epoll_create1", kEmulated, "creates in-process epoll instance in fd table"},
    {kWritev, "writev", kEmulated,
     "writes guest iovecs to guest fds (iovec pointers are host pointers)"},
    {kDup3, "dup3", kEmulated, "duplicates guest fds with flags to target index"},
    {kPipe2, "pipe2", kEmulated, "creates in-process guest pipe fds in fd table"},
    {kFcntl, "fcntl", kEmulated,
     "fcntl F_GETFD/F_SETFD (FD_CLOEXEC), F_GETFL/F_SETFL, F_DUPFD/_CLOEXEC in guest fd table"},
    {kFsync, "fsync", kEmulated, "synchronizes file and stream buffers in guest fd table"},

    // --- v1.0.6 technical-debt cleanup: previously unsupported calls ------
    {kMremap, "mremap", kPartial,
     "in-place shrink and MREMAP_MAYMOVE grow over tracked mappings; "
     "MREMAP_FIXED/DONTUNMAP not modeled"},
    {kMadvise, "madvise", kEmulated,
     "advice validated; MADV_DONTNEED zeroes anonymous private pages, "
     "other advice is a documented no-op"},
    {kFlock, "flock", kEmulated,
     "in-process advisory locks per file path (SH/EX/UN, LOCK_NB) over guest fds"},
    {kChdir, "chdir", kEmulated,
     "guest cwd tracked by the dispatch; relative paths resolve against it"},
    {kPersonality, "personality", kEmulated, "single Linux persona (PER_LINUX) reported"},
    {kArchPrctl, "arch_prctl", kPartial,
     "ARCH_SET/GET_FS/GS values recorded per context; no real TLS base switch"},
    {kSchedSetaffinity, "sched_setaffinity", kEmulated,
     "single-CPU affinity model; non-empty masks accepted for the context"},
    {kSchedGetaffinity, "sched_getaffinity", kEmulated, "reports an affinity mask with CPU 0 set"},
    {kGetdents64, "getdents64", kEmulated,
     "directory streams opened as guest fds; Linux dirent64 records emitted"},
    {kPpoll, "ppoll", kPartial,
     "readiness poll over guest fds; signal mask argument is ignored (signals unsupported)"},
    {kSetRobustList, "set_robust_list", kEmulated,
     "registration recorded; futex robust-list processing not modeled"},
    {kMemfdCreate, "memfd_create", kEmulated,
     "in-process anonymous memory file with read/write/seek/pread semantics"},
    {kIoctl, "ioctl", kPartial, "FIONREAD only; all other requests return ENOTTY"},
    {kExit, "exit", kEmulated, "flags the emulation context as stopping (thread exit)"},
    {kWait4, "wait4", kEmulated, "no child processes exist; always returns ECHILD"},

    // --- path / filesystem family (host stat/stdio backed) -----------------
    {kStat, "stat", kEmulated, "guest path stat via host stat(2); StatBuf is the guest layout"},
    {kAccess, "access", kEmulated, "F_OK/R_OK/W_OK/X_OK via host access(2)"},
    {kGetcwd, "getcwd", kEmulated, "returns the host process cwd (single-process model)"},
    {kMkdir, "mkdir", kEmulated, "mkdir via host mkdir(2); mode honored"},
    {kUnlink, "unlink", kEmulated, "unlink via host unlink(2)"},
    {kUnlinkat, "unlinkat", kEmulated,
     "AT_FDCWD only; file unlink or directory rmdir (AT_REMOVEDIR)"},
    {kReadlink, "readlink", kEmulated, "reads link via host readlink(2) or /proc/self/exe"},
    {kGettimeofday, "gettimeofday", kEmulated, "host realtime clock, timeval layout"},
    {kClockGetres, "clock_getres", kEmulated, "REALTIME/MONOTONIC resolution reported as 1 ns"},
    {kNewfstatat, "newfstatat", kEmulated, "AT_FDCWD only; AT_SYMLINK_NOFOLLOW honored via lstat"},
    {kGetrandom, "getrandom", kPartial,
     "entropy from the host /dev/urandom; GRND_RANDOM pool distinction not "
     "modeled; Orbis availability unverified [ASSUMPTION]"},

    // --- system identity & process control --------------------------------
    {kUname, "uname", kEmulated, "synthesizes Linux kernel utsname identity for guest ABI"},
    {kPrctl, "prctl", kEmulated, "emulates PR_SET_NAME and PR_GET_NAME for process/thread names"},
    {kGetuid, "getuid", kEmulated, "single-process guest identity (UID 1000)"},
    {kGetgid, "getgid", kEmulated, "single-process guest identity (GID 1000)"},
    {kGeteuid, "geteuid", kEmulated, "single-process guest identity (EUID 1000)"},
    {kGetegid, "getegid", kEmulated, "single-process guest identity (EGID 1000)"},
    {kGetppid, "getppid", kEmulated, "single-process parent context identity (PPID 1)"},
    {kSetTidAddress, "set_tid_address", kEmulated,
     "stores clear_child_tid pointer and returns guest thread id"},
    {kClockNanosleep, "clock_nanosleep", kEmulated,
     "high-resolution sleep against CLOCK_REALTIME / CLOCK_MONOTONIC"},

    // --- sockets (v1.0.8): real host sockets behind guest descriptors -------
    {kSocket, "socket", kEmulated,
     "AF_UNIX/AF_INET/AF_INET6 stream/dgram sockets over host sockets; Linux "
     "sockaddr layouts translated to the host ABI"},
    {kSocketpair, "socketpair", kEmulated, "connected guest socket pair over host socketpair(2)"},
    {kBind, "bind", kEmulated, "bind with Linux->host sockaddr translation"},
    {kConnect, "connect", kEmulated, "connect with Linux->host sockaddr translation"},
    {kListen, "listen", kEmulated, "listen on a guest stream socket"},
    {kAccept, "accept", kEmulated, "accept installs a new guest socket fd"},
    {kAccept4, "accept4", kEmulated, "accept4 with SOCK_NONBLOCK/SOCK_CLOEXEC applied via fcntl"},
    {kSendto, "sendto", kEmulated, "sendto with Linux sockaddr translation"},
    {kRecvfrom, "recvfrom", kEmulated, "recvfrom with host->Linux sockaddr translation"},
    {kSendmsg, "sendmsg", kEmulated,
     "guest msghdr/iovec translation; SCM_* ancillary data returns EOPNOTSUPP"},
    {kRecvmsg, "recvmsg", kEmulated,
     "guest msghdr/iovec translation; ancillary-data buffers return EOPNOTSUPP"},
    {kShutdown, "shutdown", kEmulated, "SHUT_RD/WR/RDWR on guest sockets"},
    {kGetsockname, "getsockname", kEmulated, "getsockname with host->Linux translation"},
    {kGetpeername, "getpeername", kEmulated, "getpeername with host->Linux translation"},
    {kSetsockopt, "setsockopt", kEmulated,
     "SOL_SOCKET option translation; unknown options ENOPROTOOPT"},
    {kGetsockopt, "getsockopt", kEmulated,
     "SOL_SOCKET option translation; SO_TYPE reports guest type"},
    {kPoll, "poll", kEmulated, "readiness poll over guest fds (millisecond timeout)"},
    {kEventfd, "eventfd", kEmulated, "legacy eventfd(2) entry point over the guest counter"},
    {kEpollCreate, "epoll_create", kEmulated, "legacy epoll_create(2) (size argument ignored)"},
    {kCloseRange, "close_range", kEmulated,
     "closes a guest fd range; CLOSE_RANGE_CLOEXEC sets FD_CLOEXEC, UNSHARE accepted"},
    {kGetrlimit, "getrlimit", kEmulated, "per-context resource limits with Linux defaults"},
    {kSetrlimit, "setrlimit", kEmulated,
     "limits validated (cur <= max, no unprivileged hard-limit raise, NOFILE "
     "ceiling 65536) then stored"},
    {kPrlimit64, "prlimit64", kEmulated, "per-context limits for pid 0 or the context id"},
    {kGetcpu, "getcpu", kEmulated, "single-CPU model: reports cpu 0, node 0"},
    {kSchedGetscheduler, "sched_getscheduler", kEmulated, "single-process scheduler policy state"},
    {kSchedSetscheduler, "sched_setscheduler", kEmulated,
     "stores SCHED_OTHER/FIFO/RR policy and validates priority ranges"},
    {kSchedGetparam, "sched_getparam", kEmulated, "reports the stored scheduler priority"},
    {kSchedSetparam, "sched_setparam", kEmulated, "validates and stores the scheduler priority"},
    {kSchedGetPriorityMax, "sched_get_priority_max", kEmulated, "policy priority ceiling"},
    {kSchedGetPriorityMin, "sched_get_priority_min", kEmulated, "policy priority floor"},

    // --- signals (v1.0.8 foundations) --------------------------------------
    {kRtSigaction, "rt_sigaction", kPartial,
     "dispositions recorded per context with Linux validation; no asynchronous "
     "signal delivery (SIGKILL/SIGSTOP uncatchable)"},
    {kRtSigprocmask, "rt_sigprocmask", kPartial,
     "blocked mask updated and queryable; delivery not implemented"},
    {kRtSigpending, "rt_sigpending", kPartial,
     "pending set recorded by kill/tgkill and reported; no delivery"},
    {kKill, "kill", kPartial,
     "signal numbers and targets validated; signals are recorded pending only"},
    {kTgkill, "tgkill", kPartial,
     "tgid/tid validated against the emulation context; recorded pending only"},
    {kSigaltstack, "sigaltstack", kPartial,
     "alternate signal stack recorded and validated (MINSIGSTKSZ); never entered"},

    // --- honestly unsupported; these are the hard blockers -----------------
    {kRtSigreturn, "rt_sigreturn", kUnsupported,
     "no signal frame exists without asynchronous delivery"},
    {kRtSigtimedwait, "rt_sigtimedwait", kUnsupported,
     "synchronous signal waits require delivery support"},
    {kRtSigqueueinfo, "rt_sigqueueinfo", kUnsupported, "queued signals require delivery support"},
    {kClone, "clone", kUnsupported,
     "HARD BLOCKER: no process/thread creation via Linux clone() on Orbis"},
    {kFork, "fork", kUnsupported, "HARD BLOCKER: no process creation API for Orbis payloads"},
    {kVfork, "vfork", kUnsupported, "HARD BLOCKER: see fork"},
    {kExecve, "execve", kUnsupported, "HARD BLOCKER: no ELF exec loader exposed to payloads"},
    {kInotifyInit1, "inotify_init1", kUnsupported,
     "no inotify watch layer in the guest fd table; events would never be delivered"},
};

const int kSyscallTableSize = static_cast<int>(sizeof(kSyscallTable) / sizeof(kSyscallTable[0]));

const char* syscall_name(int number) {
    for (int i = 0; i < kSyscallTableSize; ++i) {
        if (kSyscallTable[i].number == number && kSyscallTable[i].name) {
            return kSyscallTable[i].name;
        }
    }
    return nullptr;
}

const FreebsdMapping kFreebsdVerified[] = {
    {kRead, 3, "ps5-payload-sdk crt/syscall.h SYS_read"},
    {kWrite, 4, "ps5-payload-sdk crt/syscall.h SYS_write"},
    {kOpen, 5, "ps5-payload-sdk crt/syscall.h SYS_open"},
    {kClose, 6, "ps5-payload-sdk crt/syscall.h SYS_close"},
    {kGetpid, 20, "ps5-payload-sdk crt/syscall.h SYS_getpid"},
    {kAccess, 33, "ps5-payload-sdk crt/syscall.h SYS_access"},
    {kMunmap, 73, "ps5-payload-sdk crt/syscall.h SYS_munmap"},
    {kMprotect, 74, "ps5-payload-sdk crt/syscall.h SYS_mprotect"},
    {kMmap, 477, "ps5-payload-sdk crt/syscall.h SYS_mmap"},
    {kLseek, 478, "ps5-payload-sdk crt/syscall.h SYS_lseek"},
};

const int kFreebsdVerifiedSize =
    static_cast<int>(sizeof(kFreebsdVerified) / sizeof(kFreebsdVerified[0]));

const FreebsdMapping* freebsd_mapping(int linux_nr) {
    for (int i = 0; i < kFreebsdVerifiedSize; ++i) {
        if (kFreebsdVerified[i].linux_nr == linux_nr) {
            return &kFreebsdVerified[i];
        }
    }
    return nullptr;
}

} // namespace linux_abi
} // namespace ps5droid
