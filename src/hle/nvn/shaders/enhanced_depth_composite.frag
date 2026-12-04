#version 450
#extension GL_GOOGLE_include_directive : require
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D reduced;
layout(set=0,binding=2) uniform highp sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; highp float invW; highp float invH; highp float halfW; highp float halfH; highp float focusQ;
    uint nativeValid; highp float clipNear; highp float clipFar; highp float farBegin; highp float farEnd;
    highp float farStrength; highp float nearBegin; highp float nearEnd; highp float nearStrength;
    highp float aoRadius; highp float aoBias; highp float aoPower; } pc;
layout(location=0) out vec4 outColor;
#include "enhanced_depth_common.glsl"
vec4 reconstruct(highp vec2 uv, highp float z, vec3 original) {
    // Four half-resolution texel centers. Weight by both bilinear footprint
    // and relative depth; the nearest color alone can be on the wrong surface.
    highp vec2 t=vec2(pc.halfW,pc.halfH);
    highp vec2 f=uv/t-0.5;
    highp vec2 base=(floor(f)+0.5)*t;
    highp vec2 frac=fract(f);
    vec3 blurSum=vec3(0.0);
    float aoSum=0.0, blurWeight=0.0, aoWeight=0.0;
    float centerCoC=(pc.effects&2u)!=0u?signedCircleOfConfusion(z):0.0;
    highp float centerQ=invDistance(z);
    for(int i=0;i<4;i++) {
        highp vec2 d=vec2(float(i&1),float(i>>1));
        highp vec2 p=clamp(base+d*t,t*0.5,1.0-t*0.5);
        highp vec2 b=mix(1.0-frac,frac,d);
        highp float other=depthAt(p);
        float footprint=float(b.x*b.y);
        float aw=(pc.effects&1u)!=0u?footprint*(1.0-smoothstep(0.025,0.20,depthDifference(z,other))):0.0;
        float bw=0.0;
        if((pc.effects&2u)!=0u&&abs(centerCoC)>=0.025) {
            bw=footprint*(1.0-smoothstep(0.055,0.28,abs(centerCoC-signedCircleOfConfusion(other))));
            bw*=dofSampleWeight(centerQ,invDistance(other),centerCoC);
        }
        if(max(aw,bw)>0.001) {
            vec4 sampleValue=textureLod(reduced,p,0.0);
            blurSum+=sampleValue.rgb*bw; blurWeight+=bw;
            aoSum+=sampleValue.a*aw; aoWeight+=aw;
        }
    }
    // Soft bilateral skirt: spread AO on the receiving surface without
    // introducing another pass or crossing a depth discontinuity.
    if((pc.effects&1u)!=0u&&!sky(z)&&aoDistanceWeight(invDistance(z))>0.001) {
        const vec2 axial[4]=vec2[](vec2(1,0),vec2(-1,0),vec2(0,1),vec2(0,-1));
        for(int i=0;i<4;i++) {
            highp vec2 p=clamp((floor((uv+axial[i]*t*1.5)/t)+0.5)*t,t*0.5,1.0-t*0.5);
            float w=0.20*(1.0-smoothstep(0.018,0.14,depthDifference(z,depthAt(p))));
            if(w>0.001) {aoSum+=textureLod(reduced,p,0.0).a*w;aoWeight+=w;}
        }
    }
    // If every half-res sample is on another surface, stay with original.
    return vec4(mix(original,blurSum/max(blurWeight,0.0001),smoothstep(0.02,0.25,blurWeight)),
        mix(1.0,aoSum/max(aoWeight,0.0001),smoothstep(0.02,0.25,aoWeight)));
}
void main() {
    highp vec2 uv=gl_FragCoord.xy*vec2(pc.invW,pc.invH);
    vec4 raw=textureLod(scene,uv,0.0);
    highp float z=depthAt(uv);
    float c=(pc.effects&2u)!=0u?abs(signedCircleOfConfusion(z)):0.0;
    bool ao=(pc.effects&1u)!=0u&&!sky(z)&&aoDistanceWeight(invDistance(z))>0.001;
    if(!ao&&c<0.025) {outColor=raw;return;}
    vec4 data=reconstruct(uv,z,raw.rgb);
    vec3 color=raw.rgb;
    if(c>=0.025) color=mix(color,data.rgb,smoothstep(0.025,0.85,c));
    if(ao) color*=mix(1.0,clamp(data.a,0.62,1.0),0.95);
    outColor=vec4(color,raw.a);
}
