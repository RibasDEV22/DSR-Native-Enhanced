#include "runtime/mimic_combat.h"
using namespace dsr::player_mimic::combat;
static_assert(LocalAuthority(false,false,false)==HitAuthority::None);
static_assert(LocalAuthority(false,true,true)==HitAuthority::Host);
static_assert(LocalAuthority(false,true,false)==HitAuthority::Client);
static_assert(LocalAuthority(true,false,false)==HitAuthority::Offline);
static_assert(LocalAuthority(true,true,true)==HitAuthority::Offline);
static_assert(ReservedMimicKey(32760)&&ReservedMimicKey(32764)&&ReservedMimicKey(32765)&&ReservedMimicKey(32766));
static_assert(!ReservedMimicKey(32759)&&!ReservedMimicKey(32767)&&!ReservedMimicKey(0));
static_assert(NativeHitMode(7,HitAuthority::None)==7);
static_assert(NativeHitMode(7,HitAuthority::Offline)==6);
static_assert(NativeHitMode(7,HitAuthority::Host)==6);
static_assert(NativeHitMode(7,HitAuthority::Client)==6);
static_assert(NativeHitMode(6,HitAuthority::Client)==6);
static_assert(ValidHitReceipt({1,100,0,1,100,80,0}));
static_assert(!ValidHitReceipt({1,100,0,1,100,100,0}));
static_assert(!ValidHitReceipt({1,100,0,1,100,110,0}));
static_assert(!ValidHitReceipt({1,100,5,1,100,80,0}));
static_assert(!ValidHitReceipt({1,100,0,0,100,80,0}));
static_assert(!ValidHitReceipt({1,100,0,1,100,80,3001}));
int main(){return 0;}
