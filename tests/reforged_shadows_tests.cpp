#include "hle/nvn/reforged_shadows/policy.h"
#include <cassert>
#include <cmath>
#include <initializer_list>
using namespace dsr::reforged_shadows;
int main() {
    static_assert(AtlasTile(0,1024,1024,1024,2048)==4);
    static_assert(AtlasTile(1024,1024,1024,1024,2048)==8);
    static_assert(AtlasTile(0,0,2048,2048,2048)==0);
    static_assert(!IsAtlas(4) && IsAtlas(12));
    static_assert(ValidAtlasSize(256) && ValidAtlasSize(512) && ValidAtlasSize(1024) && ValidAtlasSize(2048));
    static_assert(!ValidAtlasSize(0) && !ValidAtlasSize(768) && !ValidAtlasSize(4096));
    static_assert(EffectiveQuality(0,2048)==0);
    static_assert(EffectiveQuality(3,512)==1);
    static_assert(EffectiveQuality(3,1024)==2);
    static_assert(EffectiveQuality(3,2048)==3);
    static_assert(EffectiveQuality(1,2048)==1);
    static_assert(Visibility(0)==1 && Visibility(1)==0);
    static_assert(Visibility(1,0.5f)==0.5f);
    static_assert(Visibility(-1)==1 && Visibility(2)==0);
    for(unsigned size : {256u,512u,1024u,2048u}) for(unsigned i=0;i<size;++i) {
        const float x=float(i)+0.5f;
        assert(x/float(size)==x*(1.0f/float(size)));
    }
    static_assert(SoftRadius(1)==.5f && SoftRadius(2)==.30f && SoftRadius(3)==0);
    // Compare optimized axis formula against direct, piecewise bilinear
    // evaluation for all binary depth comparison patterns and fractions.
    for(unsigned quality=1;quality<=3;++quality) {
        const float r=SoftRadius(quality);
        for(unsigned bits=0;bits<16;++bits) {
            const float l=float(bits&1),a=float((bits>>1)&1),
                        b=float((bits>>2)&1),rr=float((bits>>3)&1);
            auto linear=[&](float t) {
                return t<0?Mix(l,a,t+1):t>1?Mix(b,rr,t-1):Mix(a,b,t);
            };
            for(unsigned i=0;i<=100;++i) {
                const float t=i/100.0f;
                const float expected=(linear(t-r)+linear(t+r))*.5f;
                const float actual=AxialSoft(a,b,t<.5f?l:rr,t,r);
                assert(std::abs(expected-actual)<1e-6f);
                assert(actual>=-1e-6f && actual<=1+1e-6f);
                assert(AxialSoft(0,0,0,t,r)==0 && AxialSoft(1,1,1,t,r)==1);
            }
            assert(std::abs(AxialSoft(a,b,rr,1,r)-AxialSoft(b,rr,a,0,r))<1e-6f);
        }
    }
}
