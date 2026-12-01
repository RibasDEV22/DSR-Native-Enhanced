#include "runtime/mimic_invasion.h"
#include "runtime/player_mimic.h"
using namespace dsr::player_mimic;
using namespace invasion;
static_assert(EffectiveBody(Role::Offline,0)==0);
static_assert(EffectiveBody(Role::Host,8)==8);
static_assert(EffectiveBody(Role::Ally,0)==0);
static_assert(EffectiveBody(Role::Ally,8)==8);
static_assert(EffectiveBody(Role::Invader,0)==2);
static_assert(EffectiveBody(Role::Invader,8)==2);
static_assert(SourceBodyValid(0)&&SourceBodyValid(8)&&!SourceBodyValid(2));
static_assert(!SessionRole(0)&&SessionRole(1)&&SessionRole(2)&&SessionRole(3)&&!SessionRole(4)&&!SessionRole(-1));
static_assert(kNetworkRoleFrameWords==kNetworkCombatFrameWords+kNetworkPeers+1);
static_assert(DecideHit(Role::Invader,Role::Offline,Target::Npc,true,false)==HitDecision::Block);
static_assert(DecideHit(Role::Invader,Role::Offline,Target::Npc,false,false)==HitDecision::Block);
static_assert(DecideHit(Role::Ally,Role::Offline,Target::Npc,true,false)==HitDecision::Authorize);
static_assert(DecideHit(Role::Host,Role::Offline,Target::Npc,false,false)==HitDecision::Native);
static_assert(DecideHit(Role::Invader,Role::Host,Target::Player,true,false)==HitDecision::Authorize);
static_assert(DecideHit(Role::Invader,Role::Ally,Target::Player,false,true)==HitDecision::Authorize);
static_assert(DecideHit(Role::Host,Role::Invader,Target::Player,false,true)==HitDecision::Authorize);
static_assert(DecideHit(Role::Ally,Role::Invader,Target::Player,true,false)==HitDecision::Authorize);
static_assert(DecideHit(Role::Invader,Role::Invader,Target::Player,true,false)==HitDecision::Block);
static_assert(DecideHit(Role::Invader,Role::Host,Target::Player,true,true)==HitDecision::Block);
static_assert(DecideHit(Role::Host,Role::Ally,Target::Player,true,false)==HitDecision::Native);
static_assert(DecideHit(Role::Invader,Role::Offline,Target::Other,true,false)==HitDecision::Native);
static_assert(!RestBlocked(Role::Offline,0,false));
static_assert(!RestBlocked(Role::Host,0,false));
static_assert(!RestBlocked(Role::Ally,0,false));
static_assert(RestBlocked(Role::Invader,0,false));
static_assert(RestBlocked(Role::Host,1,false));
static_assert(RestBlocked(Role::Ally,2,false));
static_assert(RestBlocked(Role::Offline,0,true));
static_assert(RestBody(0,true)==2&&RestBody(8,true)==2&&RestBody(1,true)==2);
static_assert(RestBody(0,false)==0&&RestBody(8,false)==8&&RestBody(2,false)==2);
int main(){return 0;}
