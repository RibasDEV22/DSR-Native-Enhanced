#include "runtime/network_animation.h"
#include <cstdlib>
#include <iostream>
#define CHECK(condition) do { if (!(condition)) { std::cerr << "failed at " << __LINE__ << ": " << #condition << '\n'; return EXIT_FAILURE; } } while(false)
int main(){
    using namespace dsr::network_animation;
    CHECK(PersistentKey(804300,20000,true)==20000);
    CHECK(PersistentKey(804301,20000,true)==20000);
    CHECK(PersistentKey(804300,20000,false)==804300);
    CHECK(PersistentTrackMatches(20000,20000,804301,804300,true,false));
    CHECK(!PersistentTrackMatches(20000,20000,804301,804300,true,true));
    CHECK(!PersistentTrackMatches(20000,20001,804301,804300,true,false));
    CHECK(!PersistentTrackMatches(20000,20000,804301,-1,true,false));
    CHECK(!UnresolvedTrackMayBeLive(true,true,false));
    CHECK(UnresolvedTrackMayBeLive(true,true,true));
    CHECK(!UnresolvedTrackMayBeLive(true,false,true));
    CHECK(UnresolvedTrackMayBeLive(false,true,false));
    CHECK(IndependentUpperRepeat(100,200,1<<14));
    CHECK(!IndependentUpperRepeat(100,100,1<<14));
    CHECK(!IndependentUpperRepeat(100,200,0));
    CHECK(!IndependentUpperRepeat(100,-1,1<<14));
    CHECK(!IndependentUpperRepeat(100,200,-1));
    CHECK(PreferResolvedGripClip(2,804300,20000,true,true));
    CHECK(PreferResolvedGripClip(3,804300,20000,true,true));
    CHECK(!PreferResolvedGripClip(1,804300,20000,true,true));
    CHECK(!PreferResolvedGripClip(3,804300,20000,true,false));
    CHECK(!PreferResolvedGripClip(3,804300,20000,false,true));
    CHECK(!PreferResolvedGripClip(3,20000,20000,true,true));
    CHECK(NativeTickGraceMs(17)==51);
    CHECK(NativeTickGraceMs(33)==99);
    CHECK(NativeTickGraceMs(100)==200);
    CHECK(!NeedsManualTick(100,80,17,3,2));
    CHECK(NeedsManualTick(140,80,17,3,2));
    CHECK(!NeedsManualTick(140,80,17,3,3));
    CHECK(NeedsManualTick(100,0,17,3,2));
    CHECK(!NeedsManualTick(100,0,17,0,0));
    CHECK(ProtectLiveRequest(true,true,false,true));
    CHECK(ProtectLiveRequest(true,true,true,false));
    CHECK(!ProtectLiveRequest(true,true,false,false));
    CHECK(!ProtectLiveRequest(false,true,true,true));
    CHECK(!ProtectLiveRequest(true,false,true,true));
    CHECK(ExplicitRepeat(200,200,100,14,1<<14,false));
    CHECK(!ExplicitRepeat(200,300,100,14,1<<14,false));
    CHECK(!ExplicitRepeat(200,200,100,14,0,false));
    CHECK(ExplicitRepeat(804300,100,100,0,1,true));
    CHECK(PairBodySlots(true,false,false));
    CHECK(!PairBodySlots(false,false,false));
    CHECK(!PairBodySlots(true,true,false));
    CHECK(!PairBodySlots(true,false,true));
    CHECK(SlowLoopAdvance(.5f,1.f,.2f,.4f,1.f)>.5f);
    CHECK(SlowLoopAdvance(.5f,1.f,.2f,1.f,1.f)==.5f);
    CHECK(SlowLoopAdvance(.5f,1.f,-.2f,.4f,1.f)==.5f);
    CHECK(SlowLoopAdvance(.99f,1.f,.2f,.4f,1.f)==.99f);
    InstanceId ids;
    TriggerLedger triggers;
    const int loop=ids.Observe(100,0,10,2,.8f,true);
    CHECK(ids.Observe(100,0,11,2,.04f,true)==loop);
    const int action=ids.Observe(200,0,12,2,.1f,false);
    CHECK(!triggers.Seen(action));triggers.Consume(action);CHECK(triggers.Seen(action));
    CHECK(ids.Observe(100,0,13,2,.2f,true)==loop);
    CHECK(ids.Observe(200,0,12,3,.8f,false)==action);
    const int next=ids.Observe(200,0,14,2,.05f,false);
    CHECK(next!=action);CHECK(!triggers.Seen(next));
    CHECK(PhaseStep(.5f,1.f,-.2f,false,false)==.5f);
    CHECK(PhaseStep(.99f,1.f,.1f,true,false)==.99f);
    std::cout << "Mimic animation policy tests passed\n";
    return EXIT_SUCCESS;
}
