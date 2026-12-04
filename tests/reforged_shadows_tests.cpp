#include "hle/nvn/reforged_shadows/policy.h"
#include <cassert>
#include <cmath>
using namespace dsr::reforged_shadows;
int main() {
    static_assert(EffectiveQuality(0,2048)==0);
    static_assert(EffectiveQuality(3,512)==1);
    static_assert(EffectiveQuality(3,1024)==2);
    static_assert(EffectiveQuality(3,2048)==3);
    static_assert(EffectiveQuality(1,2048)==1);
    static_assert(Visibility(0)==1 && Visibility(1)==0);
    static_assert(Visibility(1,0.5f)==0.5f);
    static_assert(Visibility(-1)==1 && Visibility(2)==0);
    float previous=10;
    for (unsigned q=1;q<=3;++q) {
        const auto k=FilterKernel(q);
        assert(k.count==q+1);
        float x=0,y=0,maxr=0;
        for(unsigned i=0;i<k.count;++i) {
            x+=k.taps[i].x; y+=k.taps[i].y;
            float r=std::hypot(k.taps[i].x,k.taps[i].y);
            if(r>maxr)maxr=r;
        }
        assert(std::abs(x)<1e-5f && std::abs(y)<1e-5f);
        assert(maxr<previous);
        previous=maxr;
    }
}
