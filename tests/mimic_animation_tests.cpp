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
