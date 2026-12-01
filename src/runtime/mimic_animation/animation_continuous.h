#pragma once
#include <algorithm>
namespace dsr::network_animation {
struct StableSlot {
    int candidate=-2,observations=0;
    bool Observe(int id){
        if(candidate!=id){candidate=id;observations=1;}
        else observations=std::min(3,observations+1);
        return observations>=(id<0?3:2);
    }
};
// The requested native key stays stable across resolved locomotion variants.
// Apply this only after the caller has positively classified a persistent state.
constexpr int PersistentKey(int resolved,int requested,bool repeatRequested){
    return repeatRequested&&requested>=0?requested:resolved;
}
constexpr bool PersistentTrackMatches(int expected,int requested,int resolved,int actual,bool ownsRequest,bool clockAvailable){
    return actual>=0&&(actual==expected||(ownsRequest&&requested==expected&&
        (actual==resolved||!clockAvailable)));
}
// The upper body can own a repeating pose independently of locomotion.
constexpr bool IndependentUpperRepeat(int lowerRequest,int upperRequest,int repeatMask){
    return upperRequest>=0&&upperRequest!=lowerRequest&&repeatMask>=0&&
        (static_cast<unsigned>(repeatMask)&(1u<<14))!=0;
}
constexpr bool PreferResolvedGripClip(int grip,int resolved,int requested,bool timed,bool loop){
    return (grip==2||grip==3)&&timed&&loop&&resolved>=0&&resolved!=requested;
}
// A stale track index is not proof of an allocated native track.
constexpr bool UnresolvedTrackMayBeLive(bool loop,bool keyInRange,bool verifiedTrack){
    return keyInRange&&(!loop||verifiedTrack);
}
}
