#pragma once
// Session-only, metadata-only diagnostics. Never opens or exports shader code.
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <sstream>
#include <utility>
#include <cstddef>

namespace dsr::enhanced_rendering::render_profiler {
enum class Phase { Idle, Armed, Capturing, Timing, Ready };
struct Control {
    std::mutex mutex;
    std::atomic<uint64_t> token{0};
    std::atomic<bool> pending{false};
    bool authorized = false;
    Phase phase = Phase::Idle;
    std::string report;
};
inline Control& State() { static Control c; return c; }
inline void SetAccess(bool allowed) {
    auto& c = State();
    std::lock_guard<std::mutex> lock(c.mutex);
    if (c.authorized == allowed) return;
    c.authorized = allowed;
    ++c.token;
    c.pending.store(false, std::memory_order_release);
    c.phase = Phase::Idle;
    c.report.clear();
}
inline bool Request() {
    auto& c = State();
    std::lock_guard<std::mutex> lock(c.mutex);
    if (!c.authorized || c.phase == Phase::Armed || c.phase == Phase::Capturing || c.phase == Phase::Timing)
        return false;
    ++c.token;
    c.report.clear();
    c.phase = Phase::Armed;
    c.pending.store(true, std::memory_order_release);
    return true;
}
inline bool Pending() { return State().pending.load(std::memory_order_acquire); }
inline uint64_t Claim() {
    auto& c = State();
    if (!Pending()) return 0;
    std::lock_guard<std::mutex> lock(c.mutex);
    if (!c.authorized || c.phase != Phase::Armed) return 0;
    c.pending.store(false, std::memory_order_release);
    c.phase = Phase::Capturing;
    return c.token.load(std::memory_order_acquire);
}
inline std::string Status() {
    auto& c = State();
    std::lock_guard<std::mutex> lock(c.mutex);
    if (!c.authorized) return "Developer access required";
    switch (c.phase) {
        case Phase::Armed: return "Armed; resume gameplay";
        case Phase::Capturing: return "Capturing frame";
        case Phase::Timing: return "Waiting for GPU timestamps";
        case Phase::Ready: return "Ready to export";
        default: return "Idle";
    }
}
inline std::string Report() {
    auto& c = State();
    std::lock_guard<std::mutex> lock(c.mutex);
    return c.authorized && c.phase == Phase::Ready ? c.report : std::string{};
}
inline void Publish(uint64_t token, std::string report, bool timing) {
    auto& c = State();
    std::lock_guard<std::mutex> lock(c.mutex);
    if (!c.authorized || token != c.token.load() || c.phase != Phase::Capturing) return;
    c.report = std::move(report);
    c.phase = timing ? Phase::Timing : Phase::Ready;
}
inline void FinishTiming(uint64_t token, const std::string& timing) {
    auto& c = State();
    std::lock_guard<std::mutex> lock(c.mutex);
    if (!c.authorized || token != c.token.load() || c.phase != Phase::Timing) return;
    c.report += "\n" + timing;
    c.phase = Phase::Ready;
}
// Render-thread-owned. Two budgets preserve post-effect records even when
// thousands of geometry draws are present. Sequence IDs restore event order.
class Trace {
    uint64_t token_ = 0, seq_ = 0, omitted_ = 0;
    uint32_t pass_ = 0;
    std::string header_, priority_, geometry_;
    static constexpr size_t kPriorityBytes = 512u << 10;
    static constexpr size_t kGeometryBytes = 256u << 10;
public:
    bool Active() const { return token_ && token_ == State().token.load(std::memory_order_acquire); }
    uint64_t Token() const { return token_; }
    uint32_t Pass() const { return pass_; }
    void NextPass() { ++pass_; }
    void Begin(std::string header) {
        token_ = Claim();
        if (!token_) return;
        seq_ = omitted_ = pass_ = 0;
        header_ = std::move(header);
        priority_.clear(); geometry_.clear();
    }
    void Event(std::string_view event, bool important) {
        if (!Active()) return;
        auto& out = important ? priority_ : geometry_;
        const size_t limit = important ? kPriorityBytes : kGeometryBytes;
        ++seq_;
        std::string prefix = "seq=" + std::to_string(seq_) + " pass=" + std::to_string(pass_) + " ";
        if (prefix.size() + event.size() + 1 > limit - out.size()) { ++omitted_; return; }
        out += prefix;
        out.append(event);
        out += '\n';
    }
    void Finish(bool timing) {
        if (!token_) return;
        if (Active()) {
            std::string report = header_ + "events=" + std::to_string(seq_) +
                " pass_starts=" + std::to_string(pass_) + " omitted=" + std::to_string(omitted_) +
                "\nOrder by seq; groups below have separate size budgets.\n\n[priority: passes, small draws, copies]\n" +
                priority_ + "\n[geometry draws]\n" + geometry_;
            if (!timing) report += "\nGPU pass timing unavailable for this capture (unsupported, busy or not started).\n";
            Publish(token_, std::move(report), timing);
        }
        token_ = 0;
        std::string().swap(header_);
        std::string().swap(priority_);
        std::string().swap(geometry_);
    }
    void Abort() {
        if (Active()) Event("capture interrupted by renderer recovery", true);
        Finish(false);
    }
};
}
