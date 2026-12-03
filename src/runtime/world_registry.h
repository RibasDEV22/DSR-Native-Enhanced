#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <tuple>
#include <utility>
#include <vector>

namespace dsr::world_registry {
// Bounded map-local identity, animation timeline and optional controller bit. No pointers or raw flag banks on wire.
constexpr std::size_t kMaxRows=512;
// Type 3 is a DSRNE-only identity for a script-addressable object, not a native controller.
constexpr int32_t kObjectOnly=3;
// Activation is the native map-local MyListIdx, never a pointer or clip key.
// It is used with the full semantic key and only within the matching map.
// flagState is an optional, controller-associated single bit, not a bank.
struct Row { int32_t entity,event,type,flag,state,animation; int32_t elapsed=-1,duration=-1,activation=-1,flagState=-1; };
constexpr std::size_t kWords=10;
inline auto Key(const Row& r){return std::make_tuple(r.entity,r.event,r.type,r.flag,r.activation);}
inline bool Valid(const Row& r){
    return r.entity>0&&r.event>=-1&&r.type>=0&&r.type<=kObjectOnly&&r.flag>=-1&&
           (r.type!=0||r.flag==-1)&&
           (r.type==kObjectOnly?(r.event==-1&&r.flag==-1&&r.state==0&&r.activation==-1):(r.activation>=0&&r.activation<512))&&
           r.flagState>=-1&&r.flagState<=1&&(r.flagState==-1||(r.type==1||r.type==2))&&
           (r.flagState==-1||r.flag>=0)&&r.state>=0&&r.state<=4&&r.animation>=-1&&r.animation<=10000000&&
           ((r.elapsed==-1&&r.duration==-1)||(r.animation>=0&&r.duration>0&&r.duration<=120000&&r.elapsed>=0&&r.elapsed<=r.duration));
}
inline const char* StateName(int state){
    constexpr const char* names[]={"monitoramento","solicitação","reserva","execução","parado"};
    return state>=0&&state<=4?names[state]:"desconhecido";
}
inline std::vector<Row> Unique(std::vector<Row> input){
    input.erase(std::remove_if(input.begin(),input.end(),[](const Row& r){return !Valid(r);}),input.end());
    std::sort(input.begin(),input.end(),[](const Row& a,const Row& b){return Key(a)<Key(b);});
    std::vector<Row> out;
    for(std::size_t i=0;i<input.size();){
        std::size_t j=i+1;
        while(j<input.size()&&Key(input[j])==Key(input[i]))++j;
        if(j==i+1)out.push_back(input[i]);
        i=j;
    }
    return out;
}
inline std::vector<int32_t> Encode(uint32_t map,const std::vector<Row>& rows){
    if(!map||map>0x7fffffffu||rows.size()>kMaxRows)return {};
    std::vector<int32_t> out{static_cast<int32_t>(map),static_cast<int32_t>(rows.size())};
    out.reserve(2+rows.size()*kWords);
    for(const auto& r:rows){
        if(!Valid(r))return {};
        out.insert(out.end(),{r.entity,r.event,r.type,r.flag,r.state,r.animation,r.elapsed,r.duration,r.activation,r.flagState});
    }
    return out;
}
inline bool Decode(const int32_t* words,std::size_t n,uint32_t& map,std::vector<Row>& rows){
    if(!words||n<2||words[0]<=0||words[1]<0||words[1]>int(kMaxRows)||
       n!=2+std::size_t(words[1])*kWords)return false;
    std::vector<Row> v;
    for(std::size_t i=2;i<n;i+=kWords){
        Row r{words[i],words[i+1],words[i+2],words[i+3],words[i+4],words[i+5],words[i+6],words[i+7],words[i+8],words[i+9]};
        if(!Valid(r))return false;
        v.push_back(r);
    }
    auto unique=Unique(v);
    if(unique.size()!=v.size())return false;
    map=uint32_t(words[0]);rows=std::move(unique);return true;
}
}
