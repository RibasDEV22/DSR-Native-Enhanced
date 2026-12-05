#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D currentFrame;
layout(set=0,binding=1) uniform sampler2D previousFrame;
layout(set=0,binding=2) uniform sampler2D flowField;
layout(push_constant) uniform Params { highp vec2 invSource; highp vec2 invFlow; } pc;
layout(location=0) out vec4 outColor;
void main() {
    highp vec2 uv=gl_FragCoord.xy*pc.invSource;
    vec4 cur=textureLod(currentFrame,uv,0.0);
    vec4 f=textureLod(flowField,uv,0.0);
    // Use confidence-weighted neighboring vector if the center block is ambiguous.
    if(f.b<0.32 && f.a>0.015) {
        vec4 n=textureLod(flowField,uv+vec2(pc.invFlow.x,0.0),0.0);
        vec4 m=textureLod(flowField,uv-vec2(pc.invFlow.x,0.0),0.0);
        vec4 b=textureLod(flowField,uv+vec2(0.0,pc.invFlow.y),0.0);
        vec4 t=textureLod(flowField,uv-vec2(0.0,pc.invFlow.y),0.0);
        if(n.b>f.b) f=n;
        if(m.b>f.b) f=m;
        if(b.b>f.b) f=b;
        if(t.b>f.b) f=t;
        f.b*=0.85;
    }
    highp vec2 d=(vec2(f.rg)-0.5)*60.0*pc.invSource;
    highp vec2 a=uv-d*0.5, b=uv+d*0.5;
    vec3 oldStatic=textureLod(previousFrame,uv,0.0).rgb;
    // Avoid visible double images in a failed match; stable pixels can blend gently.
    float staticDelta=length(cur.rgb-oldStatic);
    vec3 stable=mix(0.5*(cur.rgb+oldStatic),cur.rgb,smoothstep(0.025,0.13,staticDelta));
    if(f.b<0.055 || any(lessThan(a,vec2(0.0))) || any(greaterThan(a,vec2(1.0))) ||
       any(lessThan(b,vec2(0.0))) || any(greaterThan(b,vec2(1.0)))) {
        outColor=vec4(stable,cur.a); return;
    }
    vec3 old=textureLod(previousFrame,a,0.0).rgb, next=textureLod(currentFrame,b,0.0).rgb;
    float disagreement=length(old-next);
    float confidence=smoothstep(0.055,0.50,f.b)*(1.0-smoothstep(0.07,0.24,disagreement));
    outColor=vec4(mix(stable,0.5*(old+next),confidence),cur.a);
}
