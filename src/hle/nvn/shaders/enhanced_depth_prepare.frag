#version 450
#extension GL_GOOGLE_include_directive : require
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; highp float invW; highp float invH; highp float srcW; highp float srcH; } pc;
layout(location=0) out vec4 outColor;
#include "enhanced_depth_common.glsl"
const vec2 dirs[4]=vec2[](vec2(1,0),vec2(0,1),vec2(0.7071068,0.7071068),vec2(-0.7071068,0.7071068));
float occluder(highp float delta) {
    // Small positive changes are contact occluders; reject large jumps
    // (foreground silhouettes). A lower bias exposes subtle contact shading.
    return smoothstep(0.0009,0.027,delta)*(1.0-smoothstep(0.22,0.68,delta));
}
float contactAO(highp vec2 uv, highp vec2 t, highp float z) {
    if(sky(z)) return 1.0;
    highp float q=invDistance(z);
    float occ=0.0;
    for(int i=0;i<4;i++) {
        highp vec2 d=dirs[i]*t*(i<2?3.0:7.0);
        highp float a=(invDistance(depthAt(uv+d))-q)/q;
        highp float b=(invDistance(depthAt(uv-d))-q)/q;
        // For a planar surface reciprocal depth is locally affine. Suppress
        // opposing gradients instead of treating every slope as an occluder.
        highp float curvature=max(0.0,a+b);
        float pair=max(occluder(a),occluder(b));
        float planar=smoothstep(0.0007,0.016,curvature);
        occ+=pair*planar;
    }
    // Four pairs, bounded to avoid crushing blacks.
    return 1.0-min(0.48,occ*0.145);
}
void main() {
    highp vec2 uv=gl_FragCoord.xy*vec2(pc.invW,pc.invH);
    highp vec2 t=vec2(pc.srcW,pc.srcH);
    highp float z=depthAt(uv);
    float ao=(pc.effects&1u)!=0u?contactAO(uv,t,z):1.0;
    vec3 blur=vec3(0.0);
    // AO-only path does not sample scene color at all.
    if((pc.effects&2u)!=0u) {
        vec3 center=textureLod(scene,uv,0.0).rgb;
        float c=circleOfConfusion(z,focusDepth());
        blur=center;
        if(c>0.025) {
            highp vec2 r=t*(1.5+8.5*c);
            vec3 sum=center*1.5;
            float total=1.5;
            // Six taps in a hexagon, depth-rejected before color fetch.
            const vec2 ring[6]=vec2[](vec2(1,0),vec2(0.5,0.8660254),vec2(-0.5,0.8660254),
                vec2(-1,0),vec2(-0.5,-0.8660254),vec2(0.5,-0.8660254));
            for(int i=0;i<6;i++) {
                highp vec2 p=uv+ring[i]*r;
                highp float other=depthAt(p);
                float weight=1.0-smoothstep(0.035,0.26,depthDifference(z,other));
                if(weight>0.005) {
                    sum+=textureLod(scene,p,0.0).rgb*weight;
                    total+=weight;
                }
            }
            blur=sum/total;
        }
    }
    outColor=vec4(blur,ao);
}
