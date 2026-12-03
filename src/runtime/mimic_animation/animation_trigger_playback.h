#pragma once
#include "runtime/mimic_animation/animation_native.h"
#include "runtime/hybrid_animation/action_handoff.h"
#include "runtime/hybrid_animation/critical_capture.h"

namespace dsr::player_mimic::animation {
// Returns true when the action owns this layer for the sample.
template<class SubmitClip>
inline bool ReplayTrigger(const Heap& heap,size_t index,RemoteState& n,const NetState& v,
    uintptr_t entity,uintptr_t dc,uintptr_t ds,Clock::time_point now,int l,int id,int slot,int base,
    bool ending,bool sourceBodyPair,bool sharedTrigger,bool splitUpperTrigger,bool independentUpper,
    network_animation::TriggerLedger& ledger,network_animation::TriggerIds& triggerIds,
    std::array<bool,29>& reserved,unsigned& budget,SubmitClip&& submitClip){

                const int token=v[base+4];
                const bool expired=ending||v[base]>=v[base+1]-35;
                const bool duplicate=ledger.Seen(token)||(l==1&&sharedTrigger);
                if(expired||duplicate){
                    // A paired upper action is represented by the lower
                    // writer only after that writer actually accepted it.
                    if(!ledger.Seen(token)&&(!(l==1&&sharedTrigger)||expired||
                        n.triggers[0].Seen(v[117]))){
                        ledger.Consume(token);
                        if(expired)++netTriggersExpired;
                    }
                    if(duplicate)++netTriggersIgnored;
                }else{
                    const bool upperOnFreePairSlot=slot==14&&splitUpperTrigger;
                    const bool slotAvailable=l==0||(slot!=n.layerSlot[0]&&(!reserved[slot]||upperOnFreePairSlot));
                    if(slotAvailable&&budget&&(n.failedTrigger[l]!=token||now>=n.triggerRetry[l])){
                        const auto deadline=now+std::chrono::milliseconds(v[base+1]+250);
                        const auto record=ds+size_t(slot)*0xa8;
                        const int requested=heap.Read<int32_t>(record);
                        const auto current=ReadTimeline(heap,dc,slot);
                        // A raw fallback may already have started this action before
                        // its first timed sample. Adopt only that untracked playback.
                        const bool matches=requested==id||(requested==v[8+slot]&&triggerIds.Contains(requested));
                        const bool pair=l==0&&slot==0&&sourceBodyPair&&!independentUpper&&!splitUpperTrigger;
                        // A paired action must replace both old repeat requests.
                        // Do not adopt just its lower track and leave a bool on 14.
                        const bool adopt=!pair&&hybrid_animation::CanAdoptAction(ledger.consumed>=0,n.layerId[l]==id)&&
                            n.playingTriggers[slot].id<0&&requested>=0&&n.clips[slot]==requested&&matches&&
                            ((current.id==id&&current.state<3&&!current.loop)||
                             (heap.Read<uint8_t>(record+0xa1)&&!SlotLoops(heap,ds,slot)));
                        if(!adopt)--budget;
                        if(adopt||submitClip(id,slot,l,pair,false,deadline)){
                            if(adopt){
                                n.playingTriggers[slot]={id,requested,deadline};
                                n.clipLoop[slot]=false;
                                remoteWanted[index][slot]=requested;
                                const auto ctl=Controller(heap,entity);
                                if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)
                                    Write(ctl+(l==0?0x78:0x70),uint64_t(uint32_t(requested))|(uint64_t(uint32_t(slot))<<32));
                            }
                            else ++netAnimRestarts;
                            if(ledger.consumed>=0&&n.layerId[l]==id)++netTriggerContinuations;
                            ledger.Consume(token);++netTriggersPlayed;
                            if(hybrid_animation::CriticalClip(id)){++netCriticalPlayed;netLastCriticalId=id;}
                            // Keep the previous loop's ownership until the
                            // controller explicitly stops it after submission.
                            if(n.layerSlot[l]>=0&&n.layerSlot[l]!=slot&&
                               n.layerSlot[l]!=n.layerSlot[1-l]&&!n.clipLoop[n.layerSlot[l]])
                                remoteWanted[index][n.layerSlot[l]]=-1;
                            n.layerId[l]=id;n.layerSlot[l]=slot;n.layerLoop[l]=false;
                            n.layerCandidate[l]={};n.layerMissing[l]={};
                        }else{
                            n.failedTrigger[l]=token;
                            n.triggerRetry[l]=now+std::chrono::milliseconds(150);
                        }
                    }
                }
                reserved[slot]=true;
                if(l==0&&slot==0&&sourceBodyPair&&!independentUpper&&!splitUpperTrigger)reserved[14]=true;
                if(n.layerSlot[l]>=0)reserved[n.layerSlot[l]]=true;
                if(l!=0||!ending)return true;
            
    return false;
}
} // namespace dsr::player_mimic::animation
