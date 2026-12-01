#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsr::player_mimic::combat {
// Four native equipment slots followed by four recent exact attack contexts.
// Record: two context fingerprints, age ms, five float bit patterns.
inline constexpr std::size_t kSlots=4,kRecent=4,kRecordWords=8,kWords=(kSlots+kRecent)*kRecordWords;
inline constexpr int32_t kMaxAge=1500;
using Packet=std::array<int32_t,kWords>;
using Values=std::array<float,5>;
struct Key {
    int32_t a=0,b=0;
    bool operator==(const Key& other)const{return a==other.a&&b==other.b;}
    bool Valid()const{return a>0&&b>0;}
};
// Protocol v2: explicit slot identity, distinct from legacy hashed records.
inline constexpr Key SlotKey(std::size_t slot){return {int32_t(slot+1),0x415232};}
inline int32_t Bits(float x){int32_t b;std::memcpy(&b,&x,4);return b;}
inline float Float(int32_t b){float x;std::memcpy(&x,&b,4);return x;}
inline bool ValidValues(const Values& v){
    for(float x:v)if(!std::isfinite(x)||x<0.f||x>100000.f)return false;
    return true;
}
inline void ClearRecord(Packet& p,std::size_t i){for(std::size_t j=0;j<kRecordWords;++j)p[i*kRecordWords+j]=0;}
inline bool Put(Packet& p,std::size_t i,Key key,int32_t age,const Values& v){
    if(i>=kSlots+kRecent||!key.Valid()||age<0||age>kMaxAge||!ValidValues(v))return false;
    const auto at=i*kRecordWords;p[at]=key.a;p[at+1]=key.b;p[at+2]=age;
    for(std::size_t j=0;j<v.size();++j)p[at+3+j]=Bits(v[j]);
    return true;
}
inline bool Get(const Packet& p,std::size_t i,Key& key,int32_t& age,Values& v){
    if(i>=kSlots+kRecent)return false;
    const auto at=i*kRecordWords;key={p[at],p[at+1]};age=p[at+2];
    for(std::size_t j=0;j<v.size();++j)v[j]=Float(p[at+3+j]);
    return key.Valid()&&age>=0&&age<=kMaxAge&&ValidValues(v);
}
inline Packet Normalize(Packet p){
    for(std::size_t i=0;i<kSlots+kRecent;++i){Key key;int32_t age;Values v;
        if(!Get(p,i,key,age,v))ClearRecord(p,i);
    }return p;
}
// Native ordinary weapon path: output = additive + weapon power * attack row % * effect rate.
// Convert only observed neutral results; no attribute formulas or invented values.
inline bool DecodeBase(float result,float add,float rate,float row,float& base){
    const float denominator=rate*row;
    if(!std::isfinite(result)||!std::isfinite(add)||!std::isfinite(denominator)||denominator<0.f)return false;
    // A zero coefficient for an absent elemental channel is normal.
    if(denominator<=0.00001f){
        if(std::abs(result-add)>.01f)return false;
        base=0.f;return true;
    }
    base=(result-add)/denominator;
    return std::isfinite(base)&&base>=0.f&&base<=100000.f;
}
inline bool Compose(float base,float add,float rate,float row,float& result){
    if(!std::isfinite(base)||base<0||!std::isfinite(add)||!std::isfinite(rate)||rate<0||!std::isfinite(row)||row<0)return false;
    result=add+base*rate*row;
    return std::isfinite(result)&&result>=0.f&&result<=100000.f;
}
}
