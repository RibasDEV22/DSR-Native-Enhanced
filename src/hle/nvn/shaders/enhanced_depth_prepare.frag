#version 450
#extension GL_GOOGLE_include_directive : require
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform highp sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; highp float invW; highp float invH; highp float srcW; highp float srcH; highp float focusQ;
    uint nativeValid; highp float clipNear; highp float clipFar; highp float farBegin; highp float farEnd;
    highp float farStrength; highp float nearBegin; highp float nearEnd; highp float nearStrength;
    highp float aoRadius; highp float aoBias; highp float aoPower; } pc;
layout(location=0) out vec4 outColor;
#include "enhanced_depth_common.glsl"
const vec2 dirs[4]=vec2[](vec2(1,0),vec2(0,1),vec2(0.7071068,0.7071068),vec2(-0.7071068,0.7071068));
float contactAO(highp vec2 uv, highp vec2 t, highp float z) {
    if(sky(z)) return 1.0;
    highp float q=invDistance(z);
    highp float fade=aoDistanceWeight(q);
    if(fade<0.001) return 1.0;
    // Perspective-scaled pixel radius: nearby creases get a larger footprint.
    highp float radiusScale=(pc.nativeValid&1u)!=0u?clamp(pc.aoRadius/0.56,0.15,2.0):1.0;
    highp float radius=clamp(6.8*radiusScale*sqrt(q/0.018),3.0,18.0);
    float occ=0.0;
    for(int i=0;i<4;i++) {
        highp vec2 d=dirs[i]*t*radius*(i<2?0.55:1.0);
        highp float a=(invDistance(depthAt(uv+d))-q)/q;
        highp float b=(invDistance(depthAt(uv-d))-q)/q;
        // Reciprocal depth is locally affine on a plane. Subtract the
        // opposing slope, retaining positive concave/contact curvature.
        highp float curve=max(a+b,0.0);
        highp float front=max(max(a,b),0.0);
        highp float bias=0.00035*((pc.nativeValid&1u)!=0u?clamp(pc.aoBias/0.30,0.3,2.0):1.0);
        float contact=smoothstep(bias,0.009,curve)*smoothstep(bias,0.018,front);
        // Avoid dark outlines across unrelated foreground silhouettes.
        float range=1.0-smoothstep(0.10,0.52,front);
        float support=smoothstep(0.0004,0.012,max(min(a,b),0.0));
        occ+=contact*range*mix(0.75,1.0,support);
    }
    float power=(pc.nativeValid&1u)!=0u?clamp(pc.aoPower/0.31,0.0,2.0):1.0;
    if((pc.nativeValid&1u)!=0u&&pc.aoRadius<=0.0) power=0.0;
    return 1.0-float(fade)*0.38*(1.0-exp(-occ*0.66*power));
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
        float signedC=signedCircleOfConfusion(z);
        float c=abs(signedC);
        blur=center;
        if(c>0.025) {
            // Weighted disk: inner samples fill the gaps between outer taps.
            highp vec2 r=t*(1.0+13.0*c);
            vec3 sum=center*0.65;
            float total=0.65;
            const vec2 disk[12]=vec2[](
                vec2(0.30,0.30),vec2(-0.30,0.30),vec2(-0.30,-0.30),vec2(0.30,-0.30),
                vec2(0.83,0.0),vec2(0.0,0.83),vec2(-0.83,0.0),vec2(0.0,-0.83),
                vec2(0.59,0.59),vec2(-0.59,0.59),vec2(-0.59,-0.59),vec2(0.59,-0.59));
            int count=c<0.24?4:12;
            highp float centerQ=invDistance(z);
            for(int i=0;i<count;i++) {
                highp vec2 p=uv+disk[i]*r;
                highp float other=depthAt(p);
                float neighborSigned=signedCircleOfConfusion(other);
                float neighborC=abs(neighborSigned);
                float weight=(i<4?1.0:0.58)*
                    (1.0-smoothstep(0.035,0.23,max(c-neighborC,0.0)));
                weight*=1.0-smoothstep(0.025,0.22,max(-sign(signedC)*neighborSigned,0.0));
                weight*=dofSampleWeight(centerQ,invDistance(other),signedC);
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
