#pragma once
#include <cstdint>
#include <atomic>
namespace dsr::player_mimic::invasion {
enum class Role : int32_t { Offline=0, Host=1, Ally=2, Invader=3 };
constexpr bool SessionRole(int32_t v){return v>=1 && v<=3;}
constexpr const char* Name(Role role){
    switch(role){
        case Role::Host:return "host";
        case Role::Ally:return "ally";
        case Role::Invader:return "invader";
        default:return "offline/legacy";
    }
}
inline std::atomic<Role> localRole{Role::Offline};
// The signaling roster is independent from runtime snapshot freshness.
constexpr bool RestBlocked(Role role, unsigned remoteInvaders, bool offlineInvader){
    return role==Role::Invader||remoteInvaders>0||offlineInvader;
}
constexpr uint32_t RestBody(uint32_t nativeBody,bool blocked){
    return blocked?2u:nativeBody; // native rest dispatcher rejects type 2
}
enum class Target { Other, Npc, Player };
enum class HitDecision { Native, Authorize, Block };
constexpr HitDecision DecideHit(Role attacker, Role victim, Target target,
                                bool attackerReplica, bool victimReplica){
    if(target==Target::Npc)
        return attacker==Role::Invader?HitDecision::Block:
               attackerReplica?HitDecision::Authorize:HitDecision::Native;
    if(target!=Target::Player)return HitDecision::Native;
    const bool a=attacker==Role::Invader,b=victim==Role::Invader;
    if(!a&&!b)return HitDecision::Native;
    if(a==b||(attackerReplica&&victimReplica))return HitDecision::Block;
    return HitDecision::Authorize;
}
// An offline training bot is an independent opponent regardless of its
// cosmetic role. The session policy still governs real online participants.
constexpr HitDecision DecideOfflineHit(Role attacker,Role victim,Target target,
                                       bool attackerBot,bool victimBot){
    if(target==Target::Player&&attackerBot!=victimBot)return HitDecision::Authorize;
    return DecideHit(attacker,victim,target,attackerBot,victimBot);
}
// Only recover a calculated hit if the native application omitted its HP
// setter and no observed protection word is set. Never synthesize a contact.
constexpr bool RecoverPlayerHit(bool authorized,bool setterCalled,int32_t before,int32_t after,
                                int32_t damage,uint32_t hpFlags,uint32_t targetFlags,uint32_t worldFlags){
    return authorized&&!setterCalled&&before>0&&after==before&&damage>0&&damage<=10000000&&
           !hpFlags&&!targetFlags&&!worldFlags;
}
// Experimental visual candidate, not a native TeamType.
constexpr int32_t EffectiveBody(Role role,int32_t source){return role==Role::Invader?2:source;}
constexpr bool SourceBodyValid(int32_t v){return v==0||v==8;}
}
