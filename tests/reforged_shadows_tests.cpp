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
    for(unsigned x=0;x<=20;++x) for(unsigned y=0;y<=20;++y) {
        const float u=x/20.0f,v=y/20.0f,w=OuterWeight(u,v);
        assert(w>=0 && w<=kLowSoftness+1e-6f);
        if(!x||!y||x==20||y==20) assert(w==0);
        assert(Bilinear(0,0,0,0,u,v)==0 && Bilinear(1,1,1,1,u,v)==1);
        assert(Mix(1,1,w)==1 && Mix(0,0,w)==0);
        assert(std::abs(Bilinear(0,1,0,1,u,v)-u)<1e-6f);
    }
    assert(std::abs(OuterWeight(.5f,.5f)-kLowSoftness)<1e-6f);
}
