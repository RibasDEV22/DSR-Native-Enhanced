#include "hle/nvn/enhanced_rendering/policy.h"
using namespace dsr::enhanced_rendering;
struct Config { bool original_post_fx=false, enhanced_post_fx=true, enhanced_grade=true, enhanced_glow=true, enhanced_detail=true, enhanced_vignette=false, enhanced_visual_test=false, enhanced_bloom=true, enhanced_exposure=false; int enhanced_motion_blur=0; bool enhanced_unlit_test=false; };
static_assert(BypassNativeOptional(Config{}));
static_assert(Effects(Config{}) == 39);
static_assert(Effects(Config{true,false}) == 0);
static_assert(!BypassNativeOptional(Config{true}));
static_assert(IsNativeBloom(0xc3d56b6401ccb572ull));
static_assert(!IsNativeBloom(0));
static_assert(Effects(Config{false,true,false,false,false,false,true,false,false}) == VisualTest);
static_assert(Effects(Config{false,false,true,true,true,true,true}) == 0);
static_assert(Effects(Config{false,true,false,false,false,false,false,true,true}) == (Bloom | Exposure));

static_assert(CompositeEffects(Grade | Glow | Detail | Bloom | Exposure, true, true) == Grade);
static_assert(CompositeEffects(Grade | Glow | Detail | Bloom | Exposure, false, false) == (Grade | Glow | Detail | Bloom | Exposure));
static_assert(CompositeEffects(VisualTest | Bloom, true, true) == VisualTest);

static_assert(ActiveDepthEffects(3, 0, true) == 0);
static_assert(ActiveDepthEffects(3, 1, true) == AmbientOcclusion);
static_assert(ActiveDepthEffects(2, 1, true) == 0);
static_assert(ActiveDepthEffects(3, 0, false) == 3);

static_assert(GameControlledDepthEffects(3, 0) == 3); // no observation: V4 fallback
static_assert(GameControlledDepthEffects(3, 0x300) == 0); // both disabled
static_assert(GameControlledDepthEffects(3, 0x301) == AmbientOcclusion);
static_assert(GameControlledDepthEffects(3, 0x302) == DepthOfField);
static_assert(GameControlledDepthEffects(3, 0x303) == 3);
static_assert(GameControlledDepthEffects(3, 0x100) == DepthOfField); // AO disabled, DOF unknown
static_assert(GameControlledDepthEffects(1, 0x302) == 0); // never override user selection

static_assert(Effects(Config{false,true,false,false,false,false,false,false,false,1}) == MotionBlur);
static_assert(Effects(Config{false,true,false,false,false,false,false,false,false,1,true}) == 0);
static_assert(CompositeEffects(MotionBlur, true, false) == 0);
static_assert(CompositeEffects(MotionBlur | VisualTest, false, false) == VisualTest);
