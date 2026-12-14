// PS5Droid - threads, synchronization and time platform implementation.
//
// macOS lacks C11 threads. Use pthreads there for fallible thread creation
// and standard C++ synchronization. Other targets provide C11 threads:
//   * glibc since 2.28 on Linux hosts.
//   * ps5-payload-sdk libc ships thrd.c / mtx.c / cnd.c (verified in the
//     SDK source tree).
//
// platform::Futex is implemented on top of a waiter registry (mutex + condvar
// per address) on both backends. This is fully functional for the in-process
// Linux ABI experiment; a kernel-native path (Linux futex syscall host-side,
// _umtx_op on Orbis) is a later, separately probed optimization.
#include "platform/platform.h"

#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

extern "C" {
#ifdef __APPLE__
#include <pthread.h>
#include <sched.h>
#else
#include <threads.h>
#endif
#include <time.h>
}

namespace ps5droid {
namespace platform {

uint64_t monotonic_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

uint64_t wallclock_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

void sleep_ns(uint64_t ns) {
    if (ns == 0)
        return;
    struct timespec ts;
    ts.tv_sec = static_cast<time_t>(ns / 1000000000ull);
    ts.tv_nsec = static_cast<long>(ns % 1000000000ull);
#ifdef __APPLE__
    nanosleep(&ts, nullptr);
#else
    thrd_sleep(&ts, nullptr);
#endif
}

void yield_thread() {
#ifdef __APPLE__
    sched_yield();
#else
    thrd_yield();
#endif
}

uint32_t current_thread_id() {
    // thrd_t is an opaque handle on both backends; we only need a value that
    // is distinct per live thread. Fold the pointer bits into 32 bits.
#ifdef __APPLE__
    pthread_t self = pthread_self();
#else
    thrd_t self = thrd_current();
#endif
    uintptr_t raw = 0;
    memcpy(&raw, &self, sizeof(raw) < sizeof(self) ? sizeof(raw) : sizeof(self));
    raw ^= raw >> 33;
    raw *= 0xff51afd7ed558ccdull;
    raw ^= raw >> 33;
    return static_cast<uint32_t>(raw);
}

// ---------------------------------------------------------------------------
// Thread
// ---------------------------------------------------------------------------

namespace {

struct ThreadCtx {
    Thread::Fn fn;
    void* ctx;
};

#ifdef __APPLE__
void* thread_trampoline(void* raw) {
#else
int thread_trampoline(void* raw) {
#endif
    ThreadCtx* tc = static_cast<ThreadCtx*>(raw);
    Thread::Fn fn = tc->fn;
    void* ctx = tc->ctx;
    delete tc;
    fn(ctx);
    return 0;
}

} // namespace

Thread::~Thread() {
    // Intentionally do not join in the destructor: callers must join or leak.
    (void)this;
}

bool Thread::start(Fn fn, void* ctx) {
    if (started_ || fn == nullptr)
        return false;
    fn_ = fn;
    ctx_ = ctx;
    ThreadCtx* tc = new ThreadCtx{fn, ctx};
#ifdef __APPLE__
    auto* t = new pthread_t;
    if (pthread_create(t, nullptr, thread_trampoline, tc) != 0) {
#else
    thrd_t* t = new thrd_t;
    if (thrd_create(t, thread_trampoline, tc) != thrd_success) {
#endif
        delete t;
        delete tc;
        return false;
    }
    handle_ = t;
    started_ = true;
    return true;
}

bool Thread::join() {
    if (!started_ || joined_)
        return false;
#ifdef __APPLE__
    auto* t = static_cast<pthread_t*>(handle_);
    if (pthread_join(*t, nullptr) != 0) {
#else
    thrd_t* t = static_cast<thrd_t*>(handle_);
    if (thrd_join(*t, nullptr) != thrd_success) {
#endif
        return false;
    }
    delete t;
    handle_ = nullptr;
    joined_ = true;
    return true;
}

// ---------------------------------------------------------------------------
// Mutex / CondVar
// ---------------------------------------------------------------------------

#ifdef __APPLE__
struct Mutex::Impl : std::mutex {};
struct CondVar::Impl : std::condition_variable {};

Mutex::Mutex() : impl_(new Impl) {}
Mutex::~Mutex() {
    delete impl_;
}
void Mutex::lock() {
    impl_->lock();
}
void Mutex::unlock() {
    impl_->unlock();
}

CondVar::CondVar() : impl_(new Impl) {}
CondVar::~CondVar() {
    delete impl_;
}
void CondVar::wait(Mutex& mutex) {
    std::unique_lock<std::mutex> lock(*mutex.impl_, std::adopt_lock);
    impl_->wait(lock);
    lock.release(); // The caller still owns the mutex.
}
void CondVar::notify_one() {
    impl_->notify_one();
}
void CondVar::notify_all() {
    impl_->notify_all();
}
#else
struct Mutex::Impl {
    mtx_t mtx;
};

Mutex::Mutex() : impl_(new Impl) {
    mtx_init(&impl_->mtx, mtx_plain);
}

Mutex::~Mutex() {
    mtx_destroy(&impl_->mtx);
    delete impl_;
}

void Mutex::lock() {
    mtx_lock(&impl_->mtx);
}
void Mutex::unlock() {
    mtx_unlock(&impl_->mtx);
}

struct CondVar::Impl {
    cnd_t cnd;
};

CondVar::CondVar() : impl_(new Impl) {
    cnd_init(&impl_->cnd);
}
CondVar::~CondVar() {
    cnd_destroy(&impl_->cnd);
    delete impl_;
}

void CondVar::wait(Mutex& mutex) {
    cnd_wait(&impl_->cnd, &mutex.impl_->mtx);
}

void CondVar::notify_one() {
    cnd_signal(&impl_->cnd);
}
void CondVar::notify_all() {
    cnd_broadcast(&impl_->cnd);
}
#endif

// ---------------------------------------------------------------------------
// Futex
// ---------------------------------------------------------------------------

namespace {

struct Waiter {
    std::mutex mtx;
    std::condition_variable cv;
    bool woken = false;
};

std::mutex g_futex_registry_mutex;
std::map<uint32_t*, std::vector<Waiter*>> g_futex_registry;

} // namespace

struct Futex::Impl {
    // stateless; registry is global for simplicity of cross-Futex wakes
};

Futex::Futex() : impl_(new Impl) {}
Futex::~Futex() {
    delete impl_;
}

int Futex::wait(uint32_t* addr, uint32_t expected) {
    // Correctness note: the value check and the waiter enqueue happen under
    // one registry lock, mirroring the atomicity guarantees the Linux futex
    // syscall provides in-kernel. wake() pops under the same lock, so a wake
    // cannot be lost between the check and the sleep.
    Waiter waiter;
    {
        std::lock_guard<std::mutex> guard(g_futex_registry_mutex);
        if (*addr != expected) {
            return 1; // EWOULDBLOCK semantics
        }
        g_futex_registry[addr].push_back(&waiter);
    }

    {
        std::unique_lock<std::mutex> lk(waiter.mtx);
        waiter.cv.wait(lk, [&] { return waiter.woken; });
    }

    {
        std::lock_guard<std::mutex> guard(g_futex_registry_mutex);
        auto it = g_futex_registry.find(addr);
        if (it != g_futex_registry.end()) {
            for (size_t i = 0; i < it->second.size(); ++i) {
                if (it->second[i] == &waiter) {
                    it->second.erase(it->second.begin() + static_cast<long>(i));
                    break;
                }
            }
            if (it->second.empty())
                g_futex_registry.erase(it);
        }
    }
    return waiter.woken ? 0 : 1;
}

int Futex::wake(uint32_t* addr, uint32_t count) {
    std::vector<Waiter*> to_wake;
    {
        std::lock_guard<std::mutex> guard(g_futex_registry_mutex);
        auto it = g_futex_registry.find(addr);
        if (it == g_futex_registry.end())
            return 0;
        uint32_t n = 0;
        while (n < count && !it->second.empty()) {
            to_wake.push_back(it->second.back());
            it->second.pop_back();
            ++n;
        }
    }
    for (Waiter* w : to_wake) {
        std::lock_guard<std::mutex> lk(w->mtx);
        w->woken = true;
        w->cv.notify_one();
    }
    return static_cast<int>(to_wake.size());
}

} // namespace platform
} // namespace ps5droid
