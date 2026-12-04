#version 450
#extension GL_GOOGLE_include_directive : require
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform highp sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; highp float invW; highp float invH; highp float srcW; highp float srcH; highp float focusQ; } pc;
layout(location=0) out vec4 outColor;
#include "enhanced_depth_common.glsl"
const vec2 dirs[4]=vec2[](vec2(1,0),vec2(0,1),vec2(0.7071068,0.7071068),vec2(-0.7071068,0.7071068));
float contactAO(highp vec2 uv, highp vec2 t, highp float z) {
    if(sky(z)) return 1.0;
    highp float q=invDistance(z);
    highp float fade=aoDistanceWeight(q);
    if(fade<0.001) return 1.0;
    // Perspective-scaled pixel radius: nearby creases get a larger footprint.
    highp float radius=clamp(8.0*sqrt(q/0.018),3.0,24.0);
    float occ=0.0;
    for(int i=0;i<4;i++) {
        highp vec2 d=dirs[i]*t*radius*(i<2?0.55:1.0);
        highp float a=(invDistance(depthAt(uv+d))-q)/q;
        highp float b=(invDistance(depthAt(uv-d))-q)/q;
        // Reciprocal depth is locally affine on a plane. Subtract the
        // opposing slope, retaining positive concave/contact curvature.
        highp float curve=max(a+b,0.0);
        highp float front=max(max(a,b),0.0);
        highp float bias=0.00035;
        float contact=smoothstep(bias,0.009,curve)*smoothstep(bias,0.018,front);
        // Avoid dark outlines across unrelated foreground silhouettes.
        float range=1.0-smoothstep(0.28,0.85,front);
        occ+=contact*range;
    }
    return 1.0-float(fade)*min(0.54,occ*0.18);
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
        float c=circleOfConfusion(z);
        blur=center;
        if(c>0.025) {
            highp vec2 r=t*(2.0+13.0*c);
            vec3 sum=center;
            float total=1.0;
            // Six taps in a hexagon, depth-rejected before color fetch.
            const vec2 ring[6]=vec2[](vec2(1,0),vec2(0.5,0.8660254),vec2(-0.5,0.8660254),
                vec2(-1,0),vec2(-0.5,-0.8660254),vec2(0.5,-0.8660254));
            for(int i=0;i<6;i++) {
                highp vec2 p=uv+ring[i]*r;
                highp float other=depthAt(p);
                // Far background may include different depths, but never
                // gather a sharp foreground silhouette into it.
                float neighborC=circleOfConfusion(other);
                float weight=smoothstep(0.10,0.65,neighborC);
                highp float closer=invDistance(other)/invDistance(z);
                weight*=1.0-smoothstep(2.5,8.0,closer);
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
