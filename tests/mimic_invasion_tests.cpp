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
int main(){return 0;}
