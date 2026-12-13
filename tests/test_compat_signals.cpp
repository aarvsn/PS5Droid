// PS5Droid - signal, resource-limit and scheduler ABI tests.
#include "test_framework.h"

#include <cstring>

#include "compat/linux_abi.h"
#include "compat/memory_compat.h"
#include "compat/syscall_dispatch.h"

using namespace ps5droid::compat;
using namespace ps5droid::linux_abi;

namespace {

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

PS5DROID_TEST(sigaction_roundtrip_and_validation) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    KernelSigaction act{};
    act.handler = 0x1234;
    act.flags = 0x04000000; // SA_RESTORER
    act.restorer = 0x5678;
    act.mask = 0x10;

    DispatchResult r = call(&d, kRtSigaction, 10 /*SIGUSR1*/, reinterpret_cast<uint64_t>(&act), 0,
                            sizeof(uint64_t));
    CHECK_MSG(r.ret == 0, "rt_sigaction install failed");

    KernelSigaction old{};
    r = call(&d, kRtSigaction, 10, 0, reinterpret_cast<uint64_t>(&old), sizeof(uint64_t));
    CHECK_MSG(r.ret == 0, "rt_sigaction query failed");
    CHECK_MSG(old.handler == 0x1234 && old.restorer == 0x5678 && old.mask == 0x10,
              "stored disposition mismatch");

    r = call(&d, kRtSigaction, kSigkill, reinterpret_cast<uint64_t>(&act), 0, sizeof(uint64_t));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "SIGKILL must not be catchable");
    r = call(&d, kRtSigaction, kSigstop, reinterpret_cast<uint64_t>(&act), 0, sizeof(uint64_t));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "SIGSTOP must not be catchable");
    KernelSigaction kill_old{};
    r = call(&d, kRtSigaction, kSigkill, 0, reinterpret_cast<uint64_t>(&kill_old),
             sizeof(uint64_t));
    CHECK_MSG(r.ret == 0, "querying the SIGKILL disposition must be allowed");
    r = call(&d, kRtSigaction, 0, reinterpret_cast<uint64_t>(&act), 0, sizeof(uint64_t));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "signal 0 disposition must be invalid");
    r = call(&d, kRtSigaction, 10, reinterpret_cast<uint64_t>(&act), 0, 4);
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "sigsetsize must be 8");
}

PS5DROID_TEST(sigprocmask_and_pending) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    uint64_t set = (1ull << (10 - 1)) | (1ull << (kSigkill - 1)) | (1ull << (kSigstop - 1));
    uint64_t old = 0;
    DispatchResult r = call(&d, kRtSigprocmask, kSigblock, reinterpret_cast<uint64_t>(&set),
                            reinterpret_cast<uint64_t>(&old), sizeof(uint64_t));
    CHECK_MSG(r.ret == 0 && old == 0, "rt_sigprocmask SIG_BLOCK failed");

    uint64_t current = 0;
    r = call(&d, kRtSigprocmask, kSigmaskSet, 0, reinterpret_cast<uint64_t>(&current),
             sizeof(uint64_t));
    CHECK_MSG(r.ret == 0, "rt_sigprocmask query failed");
    CHECK_MSG((current & (1ull << (10 - 1))) != 0, "SIGUSR1 must be blocked");
    CHECK_MSG((current & (1ull << (kSigkill - 1))) == 0, "SIGKILL must never be blocked");
    CHECK_MSG((current & (1ull << (kSigstop - 1))) == 0, "SIGSTOP must never be blocked");

    r = call(&d, kRtSigprocmask, kSigunblock, reinterpret_cast<uint64_t>(&set), 0,
             sizeof(uint64_t));
    CHECK_MSG(r.ret == 0, "rt_sigprocmask SIG_UNBLOCK failed");
    r = call(&d, kRtSigprocmask, 9, 0, 0, sizeof(uint64_t));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "invalid how must be EINVAL");

    // kill() records a pending signal; rt_sigpending reports it.
    r = call(&d, kKill, 0, 10);
    CHECK_MSG(r.ret == 0, "kill(self, SIGUSR1) failed");
    uint64_t pending = 0;
    r = call(&d, kRtSigpending, reinterpret_cast<uint64_t>(&pending), sizeof(uint64_t));
    CHECK_MSG(r.ret == 0 && (pending & (1ull << (10 - 1))) != 0, "pending set mismatch");

    r = call(&d, kKill, 999999, 10);
    CHECK_MSG(r.ret == -1 && r.err == kEsrch, "unknown pid must be ESRCH");
    r = call(&d, kKill, 0, 65);
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "invalid signal number must be EINVAL");
    r = call(&d, kKill, 0, 0);
    CHECK_MSG(r.ret == 0, "signal 0 existence check must succeed");
}

PS5DROID_TEST(tgkill_validates_thread_target) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    DispatchResult r = call(&d, kTgkill, 0, 0, 12);
    CHECK_MSG(r.ret == 0, "tgkill self must succeed");
    r = call(&d, kTgkill, 999999, 0, 12);
    CHECK_MSG(r.ret == -1 && r.err == kEsrch, "unknown tgid must be ESRCH");
    r = call(&d, kTgkill, 0, 999999, 12);
    CHECK_MSG(r.ret == -1 && r.err == kEsrch, "unknown tid must be ESRCH");
}

PS5DROID_TEST(sigaltstack_validation) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    KernelSigaltstack ss{};
    ss.sp = 0x10000;
    ss.size = 1024; // below MINSIGSTKSZ
    DispatchResult r = call(&d, kSigaltstack, reinterpret_cast<uint64_t>(&ss), 0);
    CHECK_MSG(r.ret == -1 && r.err == kEnomem, "small alternate stack must be ENOMEM");

    ss.size = 8192;
    r = call(&d, kSigaltstack, reinterpret_cast<uint64_t>(&ss), 0);
    CHECK_MSG(r.ret == 0, "valid alternate stack rejected");

    KernelSigaltstack old{};
    r = call(&d, kSigaltstack, 0, reinterpret_cast<uint64_t>(&old));
    CHECK_MSG(r.ret == 0 && old.sp == 0x10000 && old.size == 8192,
              "alternate stack query mismatch");

    ss.flags = kSsDisable;
    r = call(&d, kSigaltstack, reinterpret_cast<uint64_t>(&ss), 0);
    CHECK_MSG(r.ret == 0, "disabling the alternate stack failed");
    r = call(&d, kSigaltstack, 0, reinterpret_cast<uint64_t>(&old));
    CHECK_MSG(r.ret == 0 && (old.flags & kSsDisable) != 0, "disabled stack must report SS_DISABLE");

    ss.flags = 0x100; // not a valid stack_t flag
    r = call(&d, kSigaltstack, reinterpret_cast<uint64_t>(&ss), 0);
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "invalid flags must be EINVAL");
}

PS5DROID_TEST(rlimit_get_set_and_validation) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    KernelRlimit lim{};
    DispatchResult r = call(&d, kGetrlimit, kRlimitNofile, reinterpret_cast<uint64_t>(&lim));
    CHECK_MSG(r.ret == 0 && lim.cur == 1024 && lim.max == 65536, "default RLIMIT_NOFILE mismatch");

    KernelRlimit bad{};
    bad.cur = 200;
    bad.max = 100;
    r = call(&d, kSetrlimit, kRlimitNofile, reinterpret_cast<uint64_t>(&bad));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "cur > max must be EINVAL");

    KernelRlimit too_high{};
    too_high.cur = 70000;
    too_high.max = 70000;
    r = call(&d, kSetrlimit, kRlimitNofile, reinterpret_cast<uint64_t>(&too_high));
    CHECK_MSG(r.ret == -1 && r.err == kEperm, "RLIMIT_NOFILE above ceiling must be EPERM");

    KernelRlimit raise_hard{};
    raise_hard.cur = 1024;
    raise_hard.max = 8192;
    r = call(&d, kSetrlimit, kRlimitNproc, reinterpret_cast<uint64_t>(&raise_hard));
    CHECK_MSG(r.ret == -1 && r.err == kEperm, "raising a hard limit without privilege must EPERM");

    KernelRlimit ok{};
    ok.cur = 4096;
    ok.max = 8192;
    r = call(&d, kSetrlimit, kRlimitNofile, reinterpret_cast<uint64_t>(&ok));
    CHECK_MSG(r.ret == 0, "valid setrlimit failed");
    r = call(&d, kGetrlimit, kRlimitNofile, reinterpret_cast<uint64_t>(&lim));
    CHECK_MSG(r.ret == 0 && lim.cur == 4096 && lim.max == 8192, "stored rlimit mismatch");

    r = call(&d, kSetrlimit, 99, reinterpret_cast<uint64_t>(&ok));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "invalid resource must be EINVAL");

    KernelRlimit new_lim{};
    new_lim.cur = 2048;
    new_lim.max = 4096;
    r = call(&d, kPrlimit64, 0, kRlimitNofile, reinterpret_cast<uint64_t>(&new_lim),
             reinterpret_cast<uint64_t>(&lim));
    CHECK_MSG(r.ret == 0 && lim.cur == 2048, "prlimit64 set/query mismatch");
    r = call(&d, kPrlimit64, 999999, kRlimitNofile, 0, reinterpret_cast<uint64_t>(&lim));
    CHECK_MSG(r.ret == -1 && r.err == kEsrch, "prlimit64 unknown pid must be ESRCH");
}

PS5DROID_TEST(scheduler_state_and_priority_bounds) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    DispatchResult r = call(&d, kSchedGetscheduler, 0);
    CHECK_MSG(r.ret == kSchedOther, "default policy must be SCHED_OTHER");

    int priority = 50;
    r = call(&d, kSchedSetscheduler, 0, kSchedFifo, reinterpret_cast<uint64_t>(&priority));
    CHECK_MSG(r.ret == 0, "sched_setscheduler(FIFO, 50) failed");
    r = call(&d, kSchedGetscheduler, 0);
    CHECK_MSG(r.ret == kSchedFifo, "stored policy mismatch");

    int got = -1;
    r = call(&d, kSchedGetparam, 0, reinterpret_cast<uint64_t>(&got));
    CHECK_MSG(r.ret == 0 && got == 50, "stored priority mismatch");

    int invalid = 100;
    r = call(&d, kSchedSetparam, 0, reinterpret_cast<uint64_t>(&invalid));
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "priority 100 must be EINVAL");

    r = call(&d, kSchedGetPriorityMax, kSchedFifo);
    CHECK_MSG(r.ret == 99, "FIFO max priority must be 99");
    r = call(&d, kSchedGetPriorityMin, kSchedRr);
    CHECK_MSG(r.ret == 1, "RR min priority must be 1");
    r = call(&d, kSchedGetPriorityMax, 77);
    CHECK_MSG(r.ret == -1 && r.err == kEinval, "invalid policy must be EINVAL");

    int zero = 0;
    r = call(&d, kSchedSetscheduler, 0, kSchedOther, reinterpret_cast<uint64_t>(&zero));
    CHECK_MSG(r.ret == 0, "returning to SCHED_OTHER failed");
}

PS5DROID_TEST(getcpu_reports_single_cpu) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    unsigned cpu = 99;
    unsigned node = 99;
    DispatchResult r =
        call(&d, kGetcpu, reinterpret_cast<uint64_t>(&cpu), reinterpret_cast<uint64_t>(&node));
    CHECK_MSG(r.ret == 0 && cpu == 0 && node == 0, "getcpu must report cpu 0 / node 0");
}

PS5DROID_TEST(close_range_and_legacy_poll) {
    CompatMemory mem;
    SyscallDispatch d(&mem);
    int pfd[2] = {-1, -1};
    CHECK_MSG(call(&d, kPipe2, reinterpret_cast<uint64_t>(pfd), 0).ret == 0, "pipe2 failed");
    int first = pfd[0] < pfd[1] ? pfd[0] : pfd[1];
    int last = pfd[0] < pfd[1] ? pfd[1] : pfd[0];

    PollFd p{};
    p.fd = pfd[0];
    p.events = static_cast<int16_t>(kPollIn);
    DispatchResult r = call(&d, kPoll, reinterpret_cast<uint64_t>(&p), 1, 0);
    CHECK_MSG(r.ret == 0, "legacy poll on an empty pipe must time out");

    r = call(&d, kCloseRange, static_cast<uint64_t>(first), static_cast<uint64_t>(last), 0);
    CHECK_MSG(r.ret == 0, "close_range failed");
    char c = 0;
    r = call(&d, kRead, static_cast<uint64_t>(pfd[0]), reinterpret_cast<uint64_t>(&c), 1);
    CHECK_MSG(r.ret == -1 && r.err == kEbadf, "close_range must close both pipe fds");

    // CLOSE_RANGE_CLOEXEC marks descriptors instead of closing them.
    int qfd[2] = {-1, -1};
    CHECK_MSG(call(&d, kPipe2, reinterpret_cast<uint64_t>(qfd), 0).ret == 0, "pipe2 failed");
    r = call(&d, kCloseRange, static_cast<uint64_t>(qfd[0]), static_cast<uint64_t>(qfd[1]), 4);
    CHECK_MSG(r.ret == 0, "close_range CLOEXEC failed");
    r = call(&d, kFcntl, static_cast<uint64_t>(qfd[0]), kFGetfd);
    CHECK_MSG(r.ret >= 0 && (r.ret & kFdCloexec) != 0, "FD_CLOEXEC must be set");
    call(&d, kClose, static_cast<uint64_t>(qfd[0]));
    call(&d, kClose, static_cast<uint64_t>(qfd[1]));
}
