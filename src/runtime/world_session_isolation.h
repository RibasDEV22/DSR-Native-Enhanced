#pragma once
#include <cstdint>
#include <cstddef>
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
// Validating addresses does not prove that EMEVD effects/save paths are isolated.
constexpr bool NativeWorldWritesAuthorized(){return false;}
constexpr uint64_t kResourceAvailable=0x8d110,kTranslateResource=0x8cc6c;
constexpr uint64_t kNativeObjAct=0x3c9398,kNativeObjActBuild=0x3c9a88;
constexpr uint64_t kEmevdReceive=0x2073fc,kEmevdDispatch=0x206c60;
}
