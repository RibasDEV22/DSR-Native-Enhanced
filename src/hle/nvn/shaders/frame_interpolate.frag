#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D currentFrame;
layout(set=0,binding=1) uniform sampler2D previousFrame;
layout(set=0,binding=2) uniform sampler2D flowField;
layout(push_constant) uniform Params { highp vec2 invSource; highp vec2 invFlow; } pc;
layout(location=0) out vec4 outColor;
void main() {
    highp vec2 uv=gl_FragCoord.xy*pc.invSource;
    vec4 current=textureLod(currentFrame,uv,0.0);
    vec3 f=textureLod(flowField,uv,0.0).rgb;
    highp vec2 d=(vec2(f.rg)-0.5)*56.0*pc.invSource;
    highp vec2 a=uv-d*0.5, b=uv+d*0.5;
    if(f.b<0.08 || any(lessThan(a,vec2(0.0))) || any(greaterThan(a,vec2(1.0))) ||
       any(lessThan(b,vec2(0.0))) || any(greaterThan(b,vec2(1.0)))) {
        outColor=current; return;
    }
    vec4 old=textureLod(previousFrame,a,0.0), next=textureLod(currentFrame,b,0.0);
    float disagreement=length(old.rgb-next.rgb);
    // Reject disocclusions, cuts and inconsistent vectors rather than ghosting.
    float confidence=smoothstep(0.08,0.65,f.b)*(1.0-smoothstep(0.09,0.30,disagreement));
    outColor=vec4(mix(current.rgb,0.5*(old.rgb+next.rgb),confidence),current.a);
}
