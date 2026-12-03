#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <tuple>
#include <vector>

namespace dsr::world_registry {
// This transport is deliberately observation-only. Identity stability must be
// measured on two devices before any native dispatcher receives a command.
constexpr std::size_t kMaxRows=64;
struct Row { int32_t entity,event,type,flag,state,animation; };
inline auto Key(const Row& r){return std::make_tuple(r.entity,r.event,r.type,r.flag);}
inline bool Valid(const Row& r){
    return r.entity>0&&r.event>=-1&&r.type>=0&&r.type<=2&&r.flag>=-1&&
           (r.type!=0||r.flag==-1)&&r.state>=0&&r.state<=4&&r.animation>=-1&&r.animation<=10000000;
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
    if(!map||map>0x7fffffffu||rows.empty()||rows.size()>kMaxRows)return {};
    std::vector<int32_t> out{static_cast<int32_t>(map),static_cast<int32_t>(rows.size())};
    out.reserve(2+rows.size()*6);
    for(const auto& r:rows){
        if(!Valid(r))return {};
        out.insert(out.end(),{r.entity,r.event,r.type,r.flag,r.state,r.animation});
    }
    return out;
}
}
