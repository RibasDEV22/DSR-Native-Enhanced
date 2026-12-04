#include "hle/os/os.h"
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>

namespace dsr::hle::os { void NoteBlocked(bool) {} }
using namespace dsr::hle::os;
static void check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}
int main() {
    const int64_t edges[] = {INT64_MIN, INT64_MIN/12-1, INT64_MIN/12, INT64_MIN/625-1,
        INT64_MIN/625, -625, -12, -1, 0, 1, 12, 625, INT64_MAX/625,
        INT64_MAX/625+1, INT64_MAX/12, INT64_MAX/12+1, INT64_MAX};
    for (int64_t v : edges) {
        check(NsToTicks(v)==int64_t((__int128)v*12/625), "ns edge");
        check(TicksToNs(v)==int64_t((__int128)v*625/12), "tick edge");
    }
    std::mt19937_64 rng(42);
    for (int i=0;i<100000;++i) {
        const int64_t v=static_cast<int64_t>(rng());
        check(NsToTicks(v)==int64_t((__int128)v*12/625), "ns random");
        check(TicksToNs(v)==int64_t((__int128)v*625/12), "tick random");
    }
    auto seen=WaitEpoch();
    BumpWaitEpoch();
    check(WaitForEpochChange(seen,0), "pre-registration bump");
    check(!WaitForEpochChange(WaitEpoch(),1000000), "unchanged timeout");
    std::atomic<int> request{0}, completed{0};
    constexpr int rounds=1000;
    std::thread consumer([&] {
        for(int i=1;i<=rounds;++i) {
            const auto epoch=WaitEpoch();
            request.store(i,std::memory_order_release);
            check(WaitForEpochChange(epoch,250000000), "lost epoch wake");
            completed.store(i,std::memory_order_release);
        }
    });
    for(int i=1;i<=rounds;++i) {
        while(request.load(std::memory_order_acquire)<i) std::this_thread::yield();
        if(i%2==0) std::this_thread::sleep_for(std::chrono::microseconds(20));
        BumpWaitEpoch();
        while(completed.load(std::memory_order_acquire)<i) std::this_thread::yield();
    }
    consumer.join();
    std::puts("CPU timing and wake protocol: PASS");
}
