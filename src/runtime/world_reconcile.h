#pragma once
#include "runtime/world_registry.h"
#include <cstdlib>

namespace dsr::world_reconcile {
struct Comparison {
    unsigned matched=0,missing=0,logical=0,flag=0,visual=0,unknownVisual=0,unknownFlag=0;
    bool Divergent()const{return missing||logical||flag||visual;}
};
inline Comparison Compare(const std::vector<world_registry::Row>& local,
                          const std::vector<world_registry::Row>& host){
    // Decoder and catalog sort by the same complete key. Compare each
    // activation separately; an exact match on one never hides missing peers.
    Comparison result;
    for(const auto& r:host){
        auto key=world_registry::Key(r);
        auto it=std::lower_bound(local.begin(),local.end(),key,[](const auto& a,const auto& b){return world_registry::Key(a)<b;});
        if(it==local.end()||world_registry::Key(*it)!=key){++result.missing;continue;}
        ++result.matched;
        if(r.type!=world_registry::kObjectOnly&&r.state!=it->state)++result.logical;
        if(r.flag>=0){
            if(r.flagState<0||it->flagState<0)++result.unknownFlag;
            else if(r.flagState!=it->flagState)++result.flag;
        }
        if(r.animation<0||it->animation<0)++result.unknownVisual;
        else if(r.animation!=it->animation)++result.visual;
        else if(r.duration<=0||it->duration<=0)++result.unknownVisual;
        else if(std::abs(r.duration-it->duration)>250||std::abs(r.elapsed-it->elapsed)>150)++result.visual;
    }
    return result;
}
}
