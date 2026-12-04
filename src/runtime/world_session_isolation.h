#pragma once
#include <cstdint>
#include <cstddef>
#include <chrono>
#include <utility>
#include "runtime/world_registry.h"
namespace dsr::world_isolation {
enum class Region { Invalid, Personal, Temporary };
inline bool Inside(uintptr_t base,size_t bytes,uintptr_t address,size_t n){
    return base&&bytes&&address>=base&&n&&n<=bytes&&address-base<=bytes-n;
}
inline bool Overlap(uintptr_t a,size_t an,uintptr_t b,size_t bn){
    return a&&b&&an&&bn&&(a<=b?b-a<an:a-b<bn);
}
struct Banks {
    uintptr_t personal=0,temporary=0;
    size_t personalSize=0,temporarySize=0;
    bool Valid()const{
        return personal&&temporary&&personalSize&&temporarySize&&personalSize<=1048576&&temporarySize<=1048576&&
          !Overlap(personal,personalSize,temporary,temporarySize);
    }
    Region Classify(uintptr_t p,size_t size)const{
        if(!Valid())return Region::Invalid;
        if(Inside(personal,personalSize,p,size))return Region::Personal;
        if(Inside(temporary,temporarySize,p,size))return Region::Temporary;
        return Region::Invalid;
    }
};
struct Audit {int mode=-1,personal=0,temporary=0,shared=0,invalid=0;bool valid=false;};
inline bool MatchingSample(const std::vector<int32_t>& sample,std::chrono::steady_clock::time_point at,
                           uint32_t map,std::chrono::steady_clock::time_point now){
    return sample.size()>=2&&sample[0]>0&&uint32_t(sample[0])==map&&
        at!=std::chrono::steady_clock::time_point{}&&now>=at&&now-at<std::chrono::milliseconds(500);
}
// Own only portable records. No native pointer or persistent save content
// enters this overlay. Session close/reset destroys the temporary view.
struct SessionOverlay {
    using Clock=std::chrono::steady_clock;
    uint32_t map=0;
    Clock::time_point received{};
    std::vector<world_registry::Row> rows;
    void Clear(){map=0;received={};rows.clear();}
    bool Install(uint32_t id,std::vector<world_registry::Row> next,Clock::time_point now){
        if(!id||id>0x7fffffffu||next.size()>world_registry::kMaxRows)return false;
        for(const auto& r:next)if(!world_registry::Valid(r))return false;
        auto unique=world_registry::Unique(next);
        if(unique.size()!=next.size())return false;
        map=id;received=now;rows=std::move(unique);return true;
    }
    bool RefreshIfSame(uint32_t id,const std::vector<world_registry::Row>& next,Clock::time_point now){
        if(!Fresh(id,now)||rows.size()!=next.size())return false;
        for(size_t i=0;i<rows.size();++i){
            const auto& a=rows[i];const auto& b=next[i];
            if(world_registry::Key(a)!=world_registry::Key(b)||a.state!=b.state||
               a.animation!=b.animation||a.elapsed!=b.elapsed||a.duration!=b.duration||a.flagState!=b.flagState)return false;
        }
        received=now;return true;
    }
    bool Fresh(uint32_t id,Clock::time_point now)const{
        return map&&map==id&&received!=Clock::time_point{}&&now>=received&&now-received<std::chrono::seconds(5);
    }
};
// Validating addresses does not prove that EMEVD effects/save paths are isolated.
constexpr bool NativeWorldWritesAuthorized(){return false;}
constexpr uint64_t kResourceAvailable=0x8d110,kTranslateResource=0x8cc6c;
constexpr uint64_t kNativeObjAct=0x3c9398,kNativeObjActBuild=0x3c9a88;
constexpr uint64_t kEmevdReceive=0x2073fc,kEmevdDispatch=0x206c60;
}
