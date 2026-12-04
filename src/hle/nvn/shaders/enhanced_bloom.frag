#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(push_constant) uniform Params {
    uint blur; uint linearColor;
    highp vec2 invOutput; highp vec2 invSource; uint nativeValid; float nativeThreshold; float nativeStrength;
} pc;
layout(location=0) out vec4 outColor;
vec3 tap(highp vec2 uv) { return textureLod(scene, uv, 0.0).rgb; }
vec3 bright(vec3 c) {
    float y = max(max(c.r,c.g),c.b);
    float threshold = pc.linearColor != 0u ? 0.46 : 0.70;
    if(pc.nativeValid!=0u) threshold=pc.linearColor!=0u?pc.nativeThreshold*pc.nativeThreshold:pc.nativeThreshold;
    float knee = pc.linearColor != 0u ? 0.18 : 0.14;
    float soft = clamp(y-threshold+knee,0.0,2.0*knee);
    soft = soft*soft*(0.25/knee);
    return c * (max(y-threshold,soft)/max(y,0.001)) * (pc.nativeValid!=0u?pc.nativeStrength:1.0);
}
void main() {
    highp vec2 uv = gl_FragCoord.xy * pc.invOutput;
    highp vec2 t = pc.invSource;
    vec3 c;
    if (pc.blur == 0u) {
        highp vec2 o = t;
        // Average opposite bilinear taps, then apply two soft-knee operations
        // instead of four; pairing retains small highlights better than a single mean.
        vec3 a = 0.5*(tap(uv+vec2(-o.x,-o.y))+tap(uv+vec2(o.x,o.y)));
        vec3 b = 0.5*(tap(uv+vec2(o.x,-o.y))+tap(uv+vec2(-o.x,o.y)));
        c = 0.5*(bright(a)+bright(b));
    } else {
        highp vec2 o = t * 1.75;
        c = tap(uv)*0.28 + 0.18*(tap(uv+vec2(-o.x,-o.y)) + tap(uv+vec2(o.x,-o.y)) +
                                tap(uv+vec2(-o.x,o.y)) + tap(uv+vec2(o.x,o.y)));
    }
    outColor = vec4(c,1.0);
}
