#pragma once
#include "runtime/mimic_animation/animation_native.h"
#include "runtime/hybrid_animation/action_handoff.h"

namespace dsr::player_mimic::animation {
// Only the controller arbitrates ownership. A loop never consumes a trigger token.
template<class RequestLoops,class ReleaseLoop,class SubmitClip>
inline void ReplayContinuous(const Runtime& rt,const Heap& heap,size_t index,RemoteState& n,const NetState& v,const NetHints& hints,
    uintptr_t entity,uintptr_t dc,uintptr_t ds,uintptr_t dp,Clock::time_point now,int l,int id,int slot,int iw,
    bool timed,bool ending,bool sourceTrigger,bool loop,bool sourceBodyPair,bool independentUpper,bool splitUpperTrigger,
    network_animation::TriggerIds& triggerIds,std::array<bool,29>& reserved,unsigned& budget,uint32_t actionMask,
    RequestLoops&& requestLoops,ReleaseLoop&& releaseLoop,SubmitClip&& submitClip){
            // Locomotion/behavior is a persistent state, not a trigger. It
            // remains authoritative when the optional clip clock is missing.
            bool fallback=!timed;
            // Preserve a confirmed repeat request across a temporary loss of
            // the resolved clip clock. Never infer a loop from an action token.
            // The source controller may temporarily lose its upper-layer
            // handle during a grip transition. A distinct repeating raw
            // request is enough to preserve that layer, never a one-shot.
            if(l==1&&!timed&&
               network_animation::IndependentUpperRepeat(v[8],v[22],hints[0])){
                id=v[22];slot=14;
            }
            // A verified repeating raw base request is usable even before
            // the source resolves a controller handle. Prefer it to a
            // transient, stale resolved one-shot or absent clip clock.
            if(l==0&&!timed&&v[8]>=0&&
               network_animation::ExplicitSlotRepeat(hints[0],0)){
                id=v[8];slot=0;
            }
            const int sourceSlot=slot>=0?slot:(l==0?0:-1);
            const int raw=sourceSlot>=0?v[8+sourceSlot]:-1;
            const bool repeatRequested=sourceSlot>=0&&raw>=0&&hints[0]>=0&&
                (uint32_t(hints[0])&(1u<<sourceSlot));
            const bool keepGripClip=!timed&&repeatRequested&&n.layerLoop[l]&&
                n.layerSlot[l]==sourceSlot&&n.continuousRaw[l]==raw&&
                (v[57]<0||n.continuousGrip[l]==v[57])&&
                (n.continuousGrip[l]==2||n.continuousGrip[l]==3);
            const bool keepPersistentRequest=!timed&&repeatRequested&&
                (keepGripClip||(n.layerLoop[l]&&n.layerSlot[l]==sourceSlot&&n.layerId[l]==raw)||
                 raw==id||(l==0&&raw==v[68]));
            if(keepPersistentRequest){id=keepGripClip?n.layerId[l]:raw;slot=sourceSlot;}
            const bool resolvedOneShot=!timed&&slot>=0&&id>=0&&v[8+slot]==id&&!requestLoops(id,slot);
            if(l==0&&(!timed||ending)&&!resolvedOneShot&&!keepPersistentRequest){
                if(v[68]>=0&&(!timed||v[68]!=id)&&(!triggerIds.Contains(v[68])||requestLoops(v[68],0))&&Call<int>(rt,kAnimationKeyValid,dp,v[68])){id=v[68];slot=0;fallback=true;}
                else if(ending)return;
                else if(id<0&&v[8]>=0&&(!triggerIds.Contains(v[8])||requestLoops(v[8],0))){id=v[8];slot=0;}
            }
            if(id<0||slot<0||slot>28){
                const int previous=n.layerSlot[l];
                if(previous>=0){
                    if(l==1&&n.layerCandidate[l].Observe(-1)&&v[8+previous]!=n.layerId[l]&&previous!=n.layerSlot[0]){
                        if(n.layerLoop[l]&&!releaseLoop(previous)&&
                           remoteWanted[index][previous].load()==n.clips[previous]&&
                           heap.Read<int32_t>(ds+size_t(previous)*0xa8)==n.clips[previous]&&
                           SlotLoops(heap,ds,previous))return;
                        n.layerId[l]=n.layerSlot[l]=-1;n.layerLoop[l]=false;
                    }else reserved[previous]=true;
                }
                return;
            }
            if(network_animation::LoopBlocked(actionMask,slot))return;
            if(l==1&&(slot==n.layerSlot[0]||(reserved[slot]&&!(slot==14&&independentUpper))))return;
            reserved[slot]=true;
            if(n.layerSlot[l]>=0&&n.layerSlot[l]!=slot&&n.layerSlot[l]!=n.layerSlot[1-l])reserved[n.layerSlot[l]]=true;
            if(fallback)loop=keepPersistentRequest||requestLoops(id,slot);
            if(fallback&&!loop&&triggerIds.Contains(id)){++netTriggersIgnored;return;}
            // A resolved loop can change asset IDs while its native request
            // remains unchanged. Use the stable requested key if it is valid.
            // Do not alter trigger keys or any of their replay rules.
            // Grip-specific resolved clips take priority over generic keys.
            const bool gripResolved=!sourceTrigger&&
                network_animation::PreferResolvedGripClip(v[57],id,raw,timed,loop)&&
                ((n.layerLoop[l]&&n.layerId[l]==id&&n.layerSlot[l]==slot)||
                 Call<int>(rt,kAnimationKeyValid,dp,id));
            if(loop&&!sourceTrigger&&slot==sourceSlot&&repeatRequested&&!gripResolved&&!keepGripClip){
                const int key=network_animation::PersistentKey(id,raw,true);
                if(key==id||(n.layerLoop[l]&&n.layerId[l]==key&&n.layerSlot[l]==slot)||
                   Call<int>(rt,kAnimationKeyValid,dp,key))id=key;
            }
            const bool upperEnded=v[118]>=0&&!(v[121]&1)&&v[121]/2>=3;
            const bool upperObsolete=v[22]<0||upperEnded||
                (v[111]<0&&!network_animation::ExplicitSlotRepeat(hints[0],14)&&triggerIds.Contains(v[22]));
            const bool pair=l==0&&slot==0&&hybrid_animation::UpperAvailableForPair(
                independentUpper,splitUpperTrigger,sourceBodyPair,loop,upperObsolete)&&
                !network_animation::LoopBlocked(actionMask,14);
            if(pair)reserved[14]=true;
            const auto actual=ReadTimeline(heap,dc,slot);
            const auto record=ds+size_t(slot)*0xa8;
            const bool pending=heap.Read<int32_t>(record)==id&&heap.Read<uint8_t>(record+0xa1)!=0&&SlotLoops(heap,ds,slot)==loop;
            const bool same=n.layerId[l]==id&&n.layerSlot[l]==slot&&n.layerLoop[l]==loop;
            const bool ownedRepeat=loop&&heap.Read<int32_t>(record)==id&&SlotLoops(heap,ds,slot);
            const bool live=loop?network_animation::ConfirmedRepeatTrack(id,v[iw],actual.id,
                ownedRepeat,actual.loop,actual.state>=0&&actual.state<3):
                actual.id==id&&actual.state>=0&&actual.state<3&&!actual.loop;
            const bool stable=n.layerCandidate[l].Observe(id);
            // For a confirmed full-body repeat, repair its partner only,
            // not the healthy lower layer. Never replace an active trigger.
            const auto ensurePair=[&](){
                if(!loop||!pair||!budget)return;
                const auto otherRecord=ds+14*0xa8;
                const auto old=n.playingTriggers[14];
                const auto upper=ReadTimeline(heap,dc,14);
                const bool oldMatches=old.id>=0&&heap.Read<int32_t>(otherRecord)==old.requested;
                const bool resolved=upper.id==old.id;
                if(hybrid_animation::UpperActionBlocksPair(old.id>=0,oldMatches,
                    heap.Read<uint8_t>(otherRecord+0xa1)!=0,resolved,
                    resolved&&upper.state>=3,resolved&&upper.loop,now<old.deadline))return;
                const auto clearRetiredUpper=[&](){
                    if(n.layerSlot[1]==14&&!n.layerLoop[1]){
                        n.layerId[1]=n.layerSlot[1]=-1;n.layerCandidate[1]={};n.layerMissing[1]={};n.tokenRetry[1]={};
                    }
                    if(old.id>=0){n.playingTriggers[14]={};++netUpperPoseRestored;}
                };
                const bool matching=heap.Read<int32_t>(otherRecord)==id&&SlotLoops(heap,ds,14);
                if(matching){
                    const auto other=ReadTimeline(heap,dc,14);
                    const int resolved=v[112]==14?v[111]:(v[109]==0?v[108]:-1);
                    const bool otherLive=network_animation::ConfirmedRepeatTrack(
                        id,resolved,other.id,matching,other.loop,other.state>=0&&other.state<3);
                    if(otherLive){
                        n.loopWatch[14].Reset();
                        const auto ctl=Controller(heap,entity);
                        if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc){
                            const uint64_t handle=uint64_t(uint32_t(id))|(uint64_t(14)<<32);
                            if(heap.Read<uint64_t>(ctl+0x70)!=handle)Write(ctl+0x70,handle);
                        }
                        n.clips[14]=id;n.clipLoop[14]=true;remoteWanted[index][14]=id;
                        clearRetiredUpper();
                        return;
                    }
                    // Pending tracks get a grace period, not an indefinite
                    // exemption. The paired layer can recover independently.
                    if(!n.loopWatch[14].Observe(id,false,
                        heap.Read<uint8_t>(otherRecord+0xa1)||other.id<0,TickStamp()))return;
                }else n.loopWatch[14].Reset();
                if(old.id<0&&now<n.clipRetry[14])return;
                if(old.id>=0&&now<old.nextRelease)return;
                n.clipRetry[14]=now+std::chrono::milliseconds(500);
                if(old.id>=0)n.playingTriggers[14].nextRelease=n.clipRetry[14];
                --budget;
                if(submitClip(id,14,1,false,true)){++netLoopRecoveries;clearRetiredUpper();}
            };
            if(same){
                if(loop){n.continuousRaw[l]=raw;if(v[57]>=0)n.continuousGrip[l]=v[57];}
                const bool requestMatches=heap.Read<int32_t>(record)==id&&SlotLoops(heap,ds,slot)==loop;
                // An unavailable timeline is not evidence of a stopped loop.
                // Re-arm only when the engine actually displaced or ended it.
                const auto trackKey=heap.Read<uint32_t>(record+4);
                bool verifiedTrack=false;
                if(loop&&requestMatches&&actual.id<0&&(trackKey&0xffff)<=5){
                    const auto manager=heap.Read<uintptr_t>(ds+0x1310);
                    if(heap.Contains(manager,0x38)){
                        const auto track=heap.Read<uintptr_t>(manager+8+(trackKey&0xffff)*8);
                        verifiedTrack=heap.Contains(track,0x180)&&heap.Read<uint32_t>(track)==trackKey;
                    }
                }
                const bool unresolvedTrack=requestMatches&&actual.id<0&&
                    network_animation::UnresolvedTrackMayBeLive(loop,(trackKey&0xffff)<=5,verifiedTrack);
                if(live){
                    // Confirmed live bool: never re-submit. Native owns playback
                    // advancement, blending and loop wrap from this point.
                    n.layerMissing[l]={};++netAnimSuppressed;ensurePair();
                    return;
                }
                if(loop){
                    // Do not recover a bool while any one-shot still owns the
                    // layer or the same slot (actionMask was already checked
                    // by the caller, but re-check the playingTriggers edge).
                    if(n.playingTriggers[slot].id>=0&&now<n.playingTriggers[slot].deadline){
                        ++netAnimSuppressed;return;
                    }
                    if(n.layerMissing[l]==Clock::time_point{})n.layerMissing[l]=now;
                    const auto missingMs=std::chrono::duration_cast<std::chrono::milliseconds>(now-n.layerMissing[l]).count();
                    // Longer confirmed absence + rate limit. Never restart a
                    // one-shot or a still-pending request on every sample.
                    if(budget&&now>=n.tokenRetry[l]&&
                       network_animation::RecoverPersistentLoop(false,pending||unresolvedTrack,missingMs)){
                        n.tokenRetry[l]=now+std::chrono::milliseconds(750);
                        --budget;
                        if(submitClip(id,slot,l,pair,true)){++netLoopRecoveries;n.layerMissing[l]={};}
                    }else if(pending||unresolvedTrack){++netAnimSuppressed;ensurePair();}
                }else if(pending||unresolvedTrack){++netAnimSuppressed;}
                return;
            }
            if(!stable&&n.layerId[l]>=0)return;
            if(!budget||now<n.tokenRetry[l])return;
            n.tokenRetry[l]=now+std::chrono::milliseconds(150);
            // A matching cached ID alone is not evidence of playback.
            const bool adopt=live||pending;
            if(adopt||submitClip(id,slot,l,pair,loop)){
                if(!adopt){--budget;++netAnimRestarts;}
                else {n.clips[slot]=id;n.clipLoop[slot]=loop;remoteWanted[index][slot]=id;
                    const auto ctl=Controller(heap,entity);
                    if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)
                        Write(ctl+(l==0?0x78:0x70),uint64_t(uint32_t(id))|(uint64_t(uint32_t(slot))<<32));
                    if(pair&&heap.Read<int32_t>(ds+14*0xa8)==id){n.clips[14]=id;n.clipLoop[14]=loop;remoteWanted[index][14]=id;}}
                if(n.layerSlot[l]>=0&&n.layerSlot[l]!=slot&&n.layerSlot[l]!=n.layerSlot[1-l]){
                    const int old=n.layerSlot[l];
                    // Stop the actual old repeating request before dropping
                    // ownership. If budget is exhausted, auxiliary arbitration
                    // can still retire it on a later sample.
                    if(!n.clipLoop[old]||releaseLoop(old)||
                       heap.Read<int32_t>(ds+size_t(old)*0xa8)!=n.clips[old])
                        remoteWanted[index][old]=-1;
                }
                n.layerId[l]=id;n.layerSlot[l]=slot;
                n.layerLoop[l]=loop;n.layerMissing[l]={};
                if(loop){n.continuousRaw[l]=raw;n.continuousGrip[l]=v[57];}
                if(loop&&pair)ensurePair();
            }
}
} // namespace dsr::player_mimic::animation
