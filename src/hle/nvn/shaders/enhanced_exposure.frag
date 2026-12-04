#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D historyImage;
layout(push_constant) uniform Params { uint historyValid; uint linearColor; highp float adaptation; float grayKey; } pc;
layout(location=0) out vec4 outColor;
const vec3 LUMA = vec3(0.2126,0.7152,0.0722);
void main() {
    float total = 0.0;
    for (int y=0; y<5; ++y)
        for (int x=0; x<5; ++x) {
            highp vec2 uv = (vec2(x,y)+0.5)*0.2;
            float l = clamp(dot(textureLod(scene,uv,0.0).rgb,LUMA),0.0,1.0);
            total += pc.linearColor != 0u ? sqrt(l) : l;
        }
    float target = clamp(1.0 + (pc.grayKey-total*0.04)*0.65,0.84,1.20);
    float prev = pc.historyValid != 0u ? textureLod(historyImage,vec2(0.5),0.0).r : 1.0;
    outColor = vec4(mix(prev,target,pc.adaptation),0.0,0.0,1.0);
}
