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
// Experimental visual candidate, not a native TeamType.
constexpr int32_t EffectiveBody(Role role,int32_t source){return role==Role::Invader?2:source;}
constexpr bool SourceBodyValid(int32_t v){return v==0||v==8;}
}
