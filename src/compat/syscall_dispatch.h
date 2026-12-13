// PS5Droid - Linux syscall dispatch experiment.
//
// WHAT THIS IS: an in-process translation layer that accepts Linux x86_64
// syscall numbers and executes a small, honestly classified subset on top
// of the platform layer. Supported operations have REAL behavior and are
// unit tested; everything else returns -ENOSYS with an explanation.
//
// WHAT THIS IS NOT: not a Linux binary loader, not process isolation, and
// not a claim that Android userspace can run. Pointer arguments are host
// pointers (single-process emulation model).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "compat/fd_table.h"
#include "compat/linux_abi.h"
#include "compat/memory_compat.h"

namespace ps5droid {
namespace compat {

struct SyscallArgs {
    uint64_t a[6];
};

// Linux x86_64 struct sigaction (rt_sigaction payload, 32 bytes).
struct KernelSigaction {
    uint64_t handler = 0;
    uint64_t flags = 0;
    uint64_t restorer = 0;
    uint64_t mask = 0;
};

// Linux x86_64 struct rlimit and stack_t payloads.
struct KernelRlimit {
    uint64_t cur = 0;
    uint64_t max = 0;
};

struct KernelSigaltstack {
    uint64_t sp = 0;
    uint64_t size = 0;
    int32_t flags = 0;
    uint32_t pad = 0;
};

struct DispatchResult {
    int64_t ret;      // syscall return value (negative => -errno)
    int err;          // linux errno when ret < 0, else 0
    bool supported;   // false => -ENOSYS was returned
    const char* note; // never nullptr; explains the outcome
};

class SyscallDispatch {
  public:
    explicit SyscallDispatch(CompatMemory* memory, CompatFdTable* fd_table = nullptr);
    ~SyscallDispatch() = default;
    SyscallDispatch(const SyscallDispatch&) = delete;
    SyscallDispatch& operator=(const SyscallDispatch&) = delete;

    DispatchResult invoke(int linux_nr, const SyscallArgs& args);

    // Support matrix snapshot (from linux_abi table + live handler state).
    struct MatrixEntry {
        int number;
        const char* name;
        linux_abi::Support support;
        const char* note;
    };
    std::vector<MatrixEntry> matrix() const;

    uint64_t context_id() const { return context_id_; }
    bool stop_requested() const { return stop_requested_; }
    CompatMemory* memory() { return memory_; }
    CompatFdTable* fd_table() { return fd_table_; }

  private:
    DispatchResult ok(int64_t ret, const char* note);
    DispatchResult fail(int err, const char* note);
    DispatchResult nosys(const char* note);

    std::string resolve_path(const char* path) const;

    CompatMemory* memory_;
    CompatFdTable* fd_table_;
    CompatFdTable default_fd_table_;
    uint64_t context_id_;
    bool stop_requested_ = false;
    std::string guest_cwd_;
    uint64_t fs_base_ = 0;
    uint64_t gs_base_ = 0;
    uint64_t robust_list_ = 0;
    size_t robust_list_len_ = 0;

    // Signal state (foundations): dispositions, blocked mask, pending set and
    // the alternate stack. Delivery is not implemented; see linux_abi notes.
    std::array<KernelSigaction, linux_abi::kNsig + 1> sig_actions_{};
    uint64_t sig_blocked_ = 0;
    uint64_t sig_pending_ = 0;
    KernelSigaltstack altstack_{};
    bool altstack_valid_ = false;

    // Resource limits and scheduler state for the single-process model.
    std::array<KernelRlimit, 16> rlimits_{};
    int sched_policy_ = linux_abi::kSchedOther;
    int sched_priority_ = 0;
};

} // namespace compat
} // namespace ps5droid
