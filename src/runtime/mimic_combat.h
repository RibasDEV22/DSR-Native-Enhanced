#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsr::player_mimic::combat {
// Keep the existing 64-word optional P2P extension; schema-tagged records
// carry five attributes and the four weapons' actual durability.
inline constexpr std::size_t kSlots=4,kRecent=4,kRecordWords=8,kWords=(kSlots+kRecent)*kRecordWords;
inline constexpr int32_t kMaxAge=1500;
// Authority is per registered actor in the receiving game instance.
// Enemy health replication between instances is a separate protocol.
enum class HitAuthority { None, Offline, Host, Client, Blocked };
constexpr HitAuthority LocalAuthority(bool offlineBinding,bool sessionEnabled,bool hosting){
    return offlineBinding?HitAuthority::Offline:
        !sessionEnabled?HitAuthority::None:hosting?HitAuthority::Host:HitAuthority::Client;
}
constexpr bool ReservedMimicKey(int32_t key){return (key>=32760&&key<=32764)||key==32766;}
constexpr uintptr_t NativeHitMode(uintptr_t mode,HitAuthority authority){
    return (authority==HitAuthority::None||authority==HitAuthority::Blocked)?mode:mode&~uintptr_t(1);
}
// Host receipts confirm observed native HP reductions. Never use a
// receipt as a command to subtract HP or identify an NPC in another world.
inline constexpr size_t kReceiptWords=7,kReceiptLimit=32;
using HitReceipt=std::array<int32_t,kReceiptWords>; // sequence, map, logical slot, generation, before, after, age
constexpr bool ValidHitReceipt(const HitReceipt& v){
    return v[0]>0&&v[1]>0&&v[2]>=0&&v[2]<5&&v[3]>0&&
           v[4]>0&&v[4]<=10000000&&v[5]>=0&&v[5]<v[4]&&
           v[6]>=0&&v[6]<=3000;
}
using Packet=std::array<int32_t,kWords>;
using Values=std::array<float,5>;
struct Key {
    int32_t a=0,b=0;
    bool operator==(const Key& other)const{return a==other.a&&b==other.b;}
    bool Valid()const{return a>0&&b>0;}
};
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
// Schema tag separates native inputs from the two previous output protocols.
inline constexpr std::array<std::size_t,5> kStatOffsets{0x58,0x60,0x68,0x70,0x84};
using Stats=std::array<int32_t,5>;
inline constexpr Key kStatsKey{1,0x535441};
inline constexpr Key DurabilityKey(std::size_t slot,int32_t weapon){
    return weapon>=0&&weapon<0x7fffffff&&slot<kSlots?Key{weapon+1,int32_t(0x445552+slot)}:Key{};
}
inline bool ValidStats(const Stats& v){
    for(std::size_t i=0;i<v.size();++i)if(v[i]<(i==4?0:1)||v[i]>99)return false;
    return true;
}
inline bool PutStats(Packet& p,const Stats& v){
    if(!ValidStats(v))return false;
    Values f{};for(std::size_t i=0;i<v.size();++i)f[i]=float(v[i]);
    return Put(p,0,kStatsKey,0,f);
}
inline bool GetStats(const Packet& p,Stats& v){
    Key k;int32_t age;Values f{};
    if(!Get(p,0,k,age,f)||!(k==kStatsKey))return false;
    for(std::size_t i=0;i<v.size();++i){
        if(f[i]>99.f||std::floor(f[i])!=f[i])return false;
        v[i]=int32_t(f[i]);
    }
    return ValidStats(v);
}
inline bool PutDurability(Packet& p,std::size_t slot,int32_t weapon,int32_t value){
    if(slot>=kSlots||value<0||value>65535)return false;
    return Put(p,slot+1,DurabilityKey(slot,weapon),0,{float(value),0,0,0,0});
}
inline bool GetDurability(const Packet& p,std::size_t slot,int32_t weapon,int32_t& value){
    if(slot>=kSlots)return false;
    Key k;int32_t age;Values f{};
    if(!Get(p,slot+1,k,age,f)||!(k==DurabilityKey(slot,weapon))||f[0]>65535.f||std::floor(f[0])!=f[0])return false;
    value=int32_t(f[0]);return true;
}
}
