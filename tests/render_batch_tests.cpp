#include "hle/nvn/render_batch_policy.h"
#include <cassert>
#include <cstdio>
using namespace dsr::hle::nvn::render_batch;
int main() {
    for (uint32_t mask = 0; mask < 65536; ++mask) {
        uint32_t seen=0, calls=0, end=0;
        ForBindingRuns(mask,[&](uint32_t first,uint32_t count) {
            assert(count && first+count<=16);
            assert(calls==0 || first>end);
            const uint32_t run=((1u<<count)-1u)<<first;
            assert(!(seen&run)); seen|=run; end=first+count; ++calls;
        });
        assert(seen==mask);
        assert(calls==uint32_t(__builtin_popcount(mask & ~(mask<<1))));
    }
    uint64_t views[9]={1,2,3,4,5,6,7,8,9};
    auto a=MakeFramebufferKey(15,1280,720,views,9);
    assert(a==MakeFramebufferKey(15,1280,720,views,9));
    assert(a!=MakeFramebufferKey(16,1280,720,views,9));
    assert(a!=MakeFramebufferKey(15,720,1280,views,9));
    assert(a!=MakeFramebufferKey(15,1280,720,views,8));
    for(uint64_t v:views) assert(UsesView(a,v));
    assert(!UsesView(a,0)); assert(!UsesView(a,15));
    views[8]=10;
    assert(a!=MakeFramebufferKey(15,1280,720,views,9));
    auto b=MakeFramebufferKey(15,1280,720,views,1);
    assert(UsesView(b,1) && !UsesView(b,2));
    std::puts("Vulkan batching and framebuffer keys: PASS (65536 masks)");
}
