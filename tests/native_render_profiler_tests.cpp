#include "hle/nvn/enhanced_rendering/native_render_profiler.h"
#include <cassert>
#include <cstdio>
using namespace dsr::enhanced_rendering::render_profiler;
int main() {
    Trace t;
    assert(!Request() && Report().empty());
    SetAccess(true); assert(Request()); assert(!Request());
    t.Begin("metadata only\n"); assert(t.Active());
    t.NextPass(); t.Event("hdr draw", true); t.Event("world draw", false);
    auto token=t.Token(); t.Finish(true);
    assert(Report().empty()); assert(!Request());
    FinishTiming(token, "gpu ms=1.25\n");
    auto s=Report(); assert(s.find("hdr draw")!=std::string::npos);
    assert(s.find("gpu ms=1.25")!=std::string::npos);
    assert(Request()); t.Begin("second\n");
    t.Event(std::string(600u<<10,'x'),true);
    t.Event("still fits",true); t.Finish(false);
    assert(Report().find("omitted=1")!=std::string::npos);
    assert(Report().find("still fits")!=std::string::npos);
    assert(Request()); t.Begin("revoked\n");
    SetAccess(false); assert(!t.Active()); t.Finish(false); assert(Report().empty());
    SetAccess(true); assert(Request()); t.Begin("recovery\n"); t.Abort();
    assert(Report().find("interrupted")!=std::string::npos);
    std::puts("Native Render Profiler: PASS");
}
