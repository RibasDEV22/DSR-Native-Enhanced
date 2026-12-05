#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D currentFrame;
layout(set=0,binding=1) uniform sampler2D previousFrame;
layout(push_constant) uniform Params { highp vec2 invFlow; highp vec2 invSource; } pc;
layout(location=0) out vec4 outColor;
float lum(vec3 x) { return dot(x, vec3(0.299,0.587,0.114)); }
float prev(highp vec2 p) { return lum(textureLod(previousFrame,p,0.0).rgb); }
float curr(highp vec2 p) { return lum(textureLod(currentFrame,p,0.0).rgb); }
// A small block match on a 1/8-resolution grid, using full-resolution source samples.
float cost(highp vec2 p, highp vec2 d, vec3 ref) {
    highp vec2 q=p-d;
    if(any(lessThan(q,vec2(0.0)))||any(greaterThan(q,vec2(1.0)))) return 2.0;
    highp vec2 o=pc.invSource*4.0;
    vec3 b=vec3(prev(q),prev(q+o),prev(q+vec2(-o.x,o.y)));
    return dot(abs(b-ref),vec3(0.50,0.25,0.25));
}
void main() {
    highp vec2 p=gl_FragCoord.xy*pc.invFlow;
    highp vec2 o=pc.invSource*4.0;
    vec3 ref=vec3(curr(p),curr(p+o),curr(p+vec2(-o.x,o.y)));
    float zero=cost(p,vec2(0.0),ref);
    float best=zero;
    highp vec2 bestPx=vec2(0.0);
    // Three levels, with a displacement limit of 28 source pixels.
    for(int level=0;level<3;++level) {
        highp float stepPx=level==0?16.0:(level==1?8.0:4.0);
        highp vec2 center=bestPx;
        for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x) {
            if(x==0 && y==0) continue;
            highp vec2 d=clamp(center+vec2(x,y)*stepPx,vec2(-28.0),vec2(28.0));
            float e=cost(p,d*pc.invSource,ref)+0.00035*length(d);
            if(e<best) { best=e; bestPx=d; }
        }
    }
    float textureEnergy=abs(ref.x-ref.y)+abs(ref.x-ref.z);
    float conf=(1.0-smoothstep(0.035,0.14,best))*
        smoothstep(0.008,0.045,zero-best)*smoothstep(0.012,0.065,textureEnergy);
    // Static or ambiguous blocks receive no motion; the next pass uses current color.
    outColor=vec4(bestPx/56.0+0.5,conf,1.0);
}
