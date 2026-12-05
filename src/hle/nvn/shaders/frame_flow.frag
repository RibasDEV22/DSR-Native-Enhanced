#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D currentFrame;
layout(set=0,binding=1) uniform sampler2D previousFrame;
layout(set=0,binding=2) uniform sampler2D currentDepth;
layout(push_constant) uniform Params { highp vec2 invFlow; highp vec2 invSource; uint useDepth; } pc;
layout(location=0) out vec4 outColor;
float lum(vec3 c) { return dot(c,vec3(0.299,0.587,0.114)); }
float oldL(highp vec2 p) { return lum(textureLod(previousFrame,p,0.0).rgb); }
float newL(highp vec2 p) { return lum(textureLod(currentFrame,p,0.0).rgb); }
float cost(highp vec2 p,highp vec2 d,vec3 ref,highp vec2 o) {
    highp vec2 q=p-d;
    if(any(lessThan(q,vec2(0.0)))||any(greaterThan(q,vec2(1.0)))) return 2.0;
    vec3 b=vec3(oldL(q),oldL(q+o),oldL(q-o.yx*vec2(1.0,-1.0)));
    return dot(abs(b-ref),vec3(0.50,0.25,0.25));
}
void main() {
    highp vec2 p=gl_FragCoord.xy*pc.invFlow;
    highp vec2 o=pc.invSource*4.0;
    vec3 ref=vec3(newL(p),newL(p+o),newL(p-o.yx*vec2(1.0,-1.0)));
    float zero=cost(p,vec2(0.0),ref,o);
    float best=zero;
    highp vec2 motion=vec2(0.0);
    // Wider coarse search, then short axial refinement. 16 candidates rather than 24.
    for(int level=0;level<3;++level) {
        highp float stepPx=level==0?20.0:(level==1?8.0:2.0);
        highp vec2 center=motion;
        for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x) {
            if((x==0&&y==0)||(level>0&&x!=0&&y!=0)) continue;
            highp vec2 d=clamp(center+vec2(x,y)*stepPx,vec2(-30.0),vec2(30.0));
            float e=cost(p,d*pc.invSource,ref,o)+0.00022*length(d);
            if(e<best) {best=e; motion=d;}
        }
    }
    float energy=abs(ref.x-ref.y)+abs(ref.x-ref.z);
    float conf=(1.0-smoothstep(0.025,0.14,best))*
        smoothstep(0.004,0.033,zero-best)*smoothstep(0.008,0.055,energy);
    if(pc.useDepth!=0u && conf>0.04) {
        highp float z=textureLod(currentDepth,p,0.0).r;
        highp float za=textureLod(currentDepth,p+motion*pc.invSource*0.5,0.0).r;
        highp float zb=textureLod(currentDepth,p-motion*pc.invSource*0.5,0.0).r;
        highp float edge=max(abs(z-za),abs(z-zb));
        conf*=1.0-0.85*smoothstep(0.0015,0.018,edge);
    }
    outColor=vec4(motion/60.0+0.5,conf,clamp(zero,0.0,1.0));
}
