#pragma once
#include "runtime/mimic_runtime_access.h"

// Native clip-pool reader shared by player and world-object animations.
// It has no dependency on the PlayerMimic playback controller.
namespace dsr::player_mimic::runtime_access {
struct Timeline {
    int32_t id=-1,slot=-1,token=-1,state=-1;
    float time=-1,duration=-1;
    bool loop=false;
    uintptr_t clock=0,entry=0;
};
Timeline ReadClipTimeline(const Heap& heap,uintptr_t pool,uint32_t key);
}
