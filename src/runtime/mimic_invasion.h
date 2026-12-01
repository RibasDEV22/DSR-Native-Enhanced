#pragma once
#include <cstdint>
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
// Experimental visual candidate, not a native TeamType.
constexpr int32_t EffectiveBody(Role role,int32_t source){return role==Role::Invader?2:source;}
constexpr bool SourceBodyValid(int32_t v){return v==0||v==8;}
}
