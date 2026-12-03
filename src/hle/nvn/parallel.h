#pragma once
// A tiny fork-join pool for CPU-heavy work on the render thread (BC -> ETC2/RGBA8 texture conversion).
// From pull request #13 (fernanfez00).
// Run() returns once every task has run; the calling thread helps. Workers are not pinned to the cores the
// caller may be pinned to: they may use every CPU, so the efficiency cores take part too.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#if defined(__linux__)
#include <sched.h>
#include <unistd.h>
#endif

namespace dsr::hle::nvn {

class WorkPool {
public:
    static WorkPool& Get() {
        static WorkPool* p = new WorkPool();  // never destroyed: workers are detached
        return *p;
    }

    // Runs fn(0) .. fn(count - 1) on the pool and the calling thread; returns when all are done.
    void Run(size_t count, const std::function<void(size_t)>& fn) {
        if (count == 0) return;
        std::lock_guard<std::mutex> one_at_a_time(run_m_);
        // A single task has no parallel work; avoid creating the entire pool.
        if (count == 1) {
            fn(0);
            return;
        }
        EnsureStarted();
        if (workers_ == 0) {
            for (size_t i = 0; i < count; i++) fn(i);
            return;
        }
        auto b = std::make_shared<Batch>();
        b->fn = &fn;
        b->count = count;
        {
            std::lock_guard<std::mutex> lk(m_);
            batch_ = b;
            gen_++;
        }
        // The caller also works. Small batches need at most count-1 helpers.
        const size_t helpers = std::min(count - 1, size_t(workers_));
        if (helpers == size_t(workers_)) cv_.notify_all();
        else for (size_t i = 0; i < helpers; ++i) cv_.notify_one();
        Help(*b);
        std::unique_lock<std::mutex> lk(done_m_);
        done_cv_.wait(lk, [&] { return b->done.load(std::memory_order_acquire) == b->count; });
    }

    int Workers() {
        std::lock_guard<std::mutex> lk(run_m_);
        EnsureStarted();
        return workers_;
    }

private:
    struct Batch {
        const std::function<void(size_t)>* fn = nullptr;
        size_t count = 0;
        std::atomic<size_t> next{0};
        std::atomic<size_t> done{0};
    };

    void Help(Batch& b) {
        for (;;) {
            const size_t i = b.next.fetch_add(1, std::memory_order_relaxed);
            if (i >= b.count) break;
            (*b.fn)(i);
            if (b.done.fetch_add(1, std::memory_order_acq_rel) + 1 == b.count) {
                std::lock_guard<std::mutex> lk(done_m_);
                done_cv_.notify_all();
            }
        }
    }

    void EnsureStarted() {
        if (started_) return;
        started_ = true;
        const unsigned hw = std::thread::hardware_concurrency();
        workers_ = hw > 1 ? int(std::min(hw - 1, 6u)) : 0;
#ifdef DSR_POOL_FORCE_WORKERS  // tests only
        workers_ = DSR_POOL_FORCE_WORKERS;
#endif
        for (int i = 0; i < workers_; i++) std::thread([this] { WorkerMain(); }).detach();
    }

    void WorkerMain() {
#if defined(__linux__)
        cpu_set_t all;
        CPU_ZERO(&all);
        const long n = sysconf(_SC_NPROCESSORS_CONF);
        for (long c = 0; c < n && c < CPU_SETSIZE; c++) CPU_SET(c, &all);
        sched_setaffinity(0, sizeof(all), &all);  // best effort
#endif
        uint64_t seen = 0;
        for (;;) {
            std::shared_ptr<Batch> b;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return gen_ != seen; });
                seen = gen_;
                b = batch_;
            }
            if (b) Help(*b);
        }
    }

    std::mutex run_m_;
    std::mutex m_;
    std::condition_variable cv_;
    std::mutex done_m_;
    std::condition_variable done_cv_;
    std::shared_ptr<Batch> batch_;
    uint64_t gen_ = 0;
    bool started_ = false;
    int workers_ = 0;
};

}  // namespace dsr::hle::nvn
