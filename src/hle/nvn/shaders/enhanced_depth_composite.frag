#version 450
#extension GL_GOOGLE_include_directive : require
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D reduced;
layout(set=0,binding=2) uniform sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; highp float invW; highp float invH; highp float halfW; highp float halfH; } pc;
layout(location=0) out vec4 outColor;
#include "enhanced_depth_common.glsl"
vec4 reconstruct(highp vec2 uv, highp float z, vec3 original) {
    // Four half-resolution texel centers. Weight by both bilinear footprint
    // and relative depth; the nearest color alone can be on the wrong surface.
    highp vec2 t=vec2(pc.halfW,pc.halfH);
    highp vec2 f=uv/t-0.5;
    highp vec2 base=(floor(f)+0.5)*t;
    highp vec2 frac=fract(f);
    vec4 accum=vec4(0.0);
    float weight=0.0;
    for(int i=0;i<4;i++) {
        highp vec2 d=vec2(float(i&1),float(i>>1));
        highp vec2 p=clamp(base+d*t,t*0.5,1.0-t*0.5);
        highp vec2 b=mix(1.0-frac,frac,d);
        float w=float(b.x*b.y)*(1.0-smoothstep(0.025,0.20,depthDifference(z,depthAt(p))));
        if(w>0.001) {
            accum+=textureLod(reduced,p,0.0)*w;
            weight+=w;
        }
    }
    // If every half-res sample is on another surface, stay with original.
    vec4 fallback=vec4(original,1.0);
    return mix(fallback,accum/max(weight,0.0001),smoothstep(0.02,0.25,weight));
}
void main() {
    highp vec2 uv=gl_FragCoord.xy*vec2(pc.invW,pc.invH);
    vec4 raw=textureLod(scene,uv,0.0);
    highp float z=depthAt(uv);
    float c=(pc.effects&2u)!=0u?circleOfConfusion(z,focusDepth()):0.0;
    bool ao=(pc.effects&1u)!=0u&&!sky(z);
    if(!ao&&c<0.025) {outColor=raw;return;}
    vec4 data=reconstruct(uv,z,raw.rgb);
    vec3 color=raw.rgb;
    if(c>=0.025) color=mix(color,data.rgb,c*0.9);
    if(ao) color*=clamp(data.a,0.52,1.0);
    outColor=vec4(color,raw.a);
}
