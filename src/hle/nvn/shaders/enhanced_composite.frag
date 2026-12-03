#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(push_constant) uniform Params {
    uint effects;
    uint linearColor;
    highp vec2 invOutput;
} pc;
layout(location=0) out vec4 outColor;
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
vec3 displayColor(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return pc.linearColor != 0u ? sqrt(c) : c;
}
void main() {
    highp vec2 uv = gl_FragCoord.xy * pc.invOutput;
    vec4 raw = texture(scene, uv);
    vec3 c = displayColor(raw.rgb);
    if ((pc.effects & 16u) != 0u) {
        c = vec3(0.30 + c.r * 0.65, c.g * 0.14, 0.32 + c.b * 0.64);
        if (pc.linearColor != 0u) c *= c;
        outColor = vec4(c, raw.a);
        return;
    }
    if ((pc.effects & 6u) != 0u) {
        highp vec2 stepUV = 1.0 / vec2(textureSize(scene, 0));
        vec3 n = displayColor(texture(scene, uv + vec2(0.0, -stepUV.y)).rgb);
        vec3 s = displayColor(texture(scene, uv + vec2(0.0, stepUV.y)).rgb);
        vec3 e = displayColor(texture(scene, uv + vec2(stepUV.x, 0.0)).rgb);
        vec3 w = displayColor(texture(scene, uv + vec2(-stepUV.x, 0.0)).rgb);
        vec3 avg = (n+s+e+w)*0.25;
        if ((pc.effects & 4u) != 0u) {
            vec3 lo = min(c,min(min(n,s),min(e,w)));
            vec3 hi = max(c,max(max(n,s),max(e,w)));
            float edge = dot(hi-lo, LUMA);
            c = clamp(c + (c-avg)*(0.28*(1.0-smoothstep(0.20,0.65,edge))),lo,hi);
        }
        if ((pc.effects & 2u) != 0u) {
            float bright = smoothstep(0.68,0.98,dot(avg,LUMA));
            c += avg * (0.14 * bright) * (1.0-c);
        }
    }
    if ((pc.effects & 1u) != 0u) {
        float y = dot(c,LUMA);
        c = mix(vec3(y),c,1.12);
        // Gentle display-referred contrast; preserve black and white endpoints.
        c += (c-0.5)*c*(1.0-c)*0.62;
    }
    if ((pc.effects & 8u) != 0u) {
        highp vec2 p = uv * 2.0 - 1.0;
        c *= 1.0 - 0.18*smoothstep(0.38,1.6,dot(p,p));
    }
    c = clamp(c,0.0,1.0);
    if (pc.linearColor != 0u) c *= c;
    outColor = vec4(c,raw.a);
}
