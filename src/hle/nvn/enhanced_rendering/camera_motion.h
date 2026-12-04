#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dsr::enhanced_rendering {
// Camera-only angular motion. The guest's vertex cbuf uses row vectors; reject
// anything that does not resemble an orthogonal perspective camera basis.
struct MotionVec { float x=0, y=0, z=0; };
inline float MotionDot(MotionVec a, MotionVec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline float MotionLength(MotionVec a) { return std::sqrt(MotionDot(a,a)); }
inline MotionVec MotionUnit(MotionVec a, float n) { return {a.x/n,a.y/n,a.z/n}; }
struct MotionCamera {
    MotionVec right{}, up{}, forward{};
    float sx=0, sy=0;
    bool valid=false;
};
inline MotionCamera ReadMotionCamera(const float (&m)[16]) {
    for (float x:m) if (!std::isfinite(x)) return {};
    const MotionVec a{m[0],m[1],m[2]}, b{m[4],m[5],m[6]}, w{m[12],m[13],m[14]};
    const float la=MotionLength(a), lb=MotionLength(b), lw=MotionLength(w);
    if (!(la>0.01f && lb>0.01f && lw>0.01f && la<100.f && lb<100.f && lw<100.f)) return {};
    MotionCamera c{MotionUnit(a,la),MotionUnit(b,lb),MotionUnit(w,lw),la/lw,lb/lw,true};
    if (c.sx<0.15f || c.sx>10.f || c.sy<0.15f || c.sy>10.f ||
        std::fabs(MotionDot(c.right,c.up))>0.06f ||
        std::fabs(MotionDot(c.right,c.forward))>0.06f ||
        std::fabs(MotionDot(c.up,c.forward))>0.06f) return {};
    return c;
}
struct MotionUV { float x=0, y=0; bool active=false; };
inline MotionUV CameraShutter(const MotionCamera& prev,const MotionCamera& now,
                              float dt,int quality,float width,float height) {
    if (!prev.valid || !now.valid || quality<=0 || width<=0 || height<=0 ||
        !std::isfinite(dt) || dt<0.004f || dt>0.10f) return {};
    const float forward=MotionDot(prev.forward,now.forward);
    // Camera cuts, zoom and mismatched constant layouts are not motion.
    if (forward<0.975f || MotionDot(prev.right,now.right)<0.975f ||
        MotionDot(prev.up,now.up)<0.975f ||
        std::fabs(now.sx/prev.sx-1.f)>0.035f ||
        std::fabs(now.sy/prev.sy-1.f)>0.035f) return {};
    // Rough screen-center displacement; a fixed 60 Hz-equivalent shutter,
    // conservative strength and a subpixel dead zone avoid stationary blur.
    const float scale=0.5f*0.32f*std::clamp((1.f/60.f)/dt,0.25f,2.f)/forward;
    float x=MotionDot(prev.right,now.forward)*prev.sx*scale;
    float y=MotionDot(prev.up,now.forward)*prev.sy*scale;
    const float pixels=std::sqrt(x*x*width*width+y*y*height*height);
    if (!std::isfinite(pixels) || pixels<0.65f) return {};
    const float radius=quality==1?3.f:quality==2?5.f:7.f;
    const float weight=std::min(1.f,radius/pixels)*std::clamp((pixels-0.65f)/1.5f,0.f,1.f);
    return {x*weight,y*weight,true};
}
} // namespace dsr::enhanced_rendering
