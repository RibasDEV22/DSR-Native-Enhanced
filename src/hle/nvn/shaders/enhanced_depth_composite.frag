#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D reduced;
layout(set=0,binding=2) uniform sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; float invW; float invH; float halfW; float halfH; } pc;
layout(location=0) out vec4 outColor;
highp float zAt(highp vec2 p) {return textureLod(depthImage,p,0.0).r;}
void main() {
    highp vec2 uv=gl_FragCoord.xy*vec2(pc.invW,pc.invH);
    vec4 raw=textureLod(scene,uv,0.0);
    highp float z=zAt(uv);
    if(z>=0.9999) {outColor=raw;return;}
    highp vec2 ht=vec2(pc.halfW,pc.halfH);
    highp vec2 p=(floor(uv/ht)+0.5)*ht;
    highp float dz=abs(z-zAt(p))/max(1.0-z,0.002);
    float safe=1.0-smoothstep(0.015,0.12,dz);
    vec4 data=textureLod(reduced,p,0.0);
    // Smooth interpolation on matching-depth surfaces, nearest sample near discontinuities.
    vec4 smoothData=textureLod(reduced,uv,0.0);
    data=mix(data,smoothData,safe*0.8);
    vec3 color=raw.rgb;
    if((pc.effects&2u)!=0u) {
        highp float focus=zAt(vec2(0.5));
        float c=focus>=0.9999?0.0:smoothstep(0.18,1.5,abs(focus-z)/max(1.0-focus,0.002));
        color=mix(color,data.rgb,c*safe*0.85);
    }
    if((pc.effects&1u)!=0u) color*=mix(1.0,data.a,safe);
    outColor=vec4(color,raw.a);
}
