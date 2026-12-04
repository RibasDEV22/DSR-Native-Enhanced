#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D bloomImage;
layout(set=0,binding=2) uniform sampler2D exposureImage;
layout(push_constant) uniform Params {
    uint effects;
    uint linearColor;
    highp vec2 invOutput;
    highp vec2 invSource;
    uint aaMode; float vividScale; float nativeGlow;
    uint motionQuality; highp vec2 motionUv;
} pc;
layout(location=0) out vec4 outColor;

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
float aaLuma(vec3 c) {
    if (pc.linearColor != 0u) c = sqrt(max(c, vec3(0.0)));
    return dot(c, LUMA);
}
float aaAt(highp vec2 p) { return aaLuma(textureLod(scene, p, 0.0).rgb); }
// FXAA-inspired edge search: bounded work, early exit in flat regions.
// Quality uses diagonal curvature and a longer search; alpha remains untouched.
vec3 edgeAA(highp vec2 uv, vec3 center) {
    highp vec2 t = pc.invSource;
    float m = aaLuma(center);
    float n = aaAt(uv - vec2(0.0,t.y)), s = aaAt(uv + vec2(0.0,t.y));
    float w = aaAt(uv - vec2(t.x,0.0)), e = aaAt(uv + vec2(t.x,0.0));
    float lo = min(m,min(min(n,s),min(w,e))), hi = max(m,max(max(n,s),max(w,e)));
    if (hi-lo < max(0.0312,hi*0.063)) return center;
    float h = abs(n+s-2.0*m), v = abs(w+e-2.0*m);
    if (pc.aaMode == 2u) {
        float nw=aaAt(uv-t), ne=aaAt(uv+vec2(t.x,-t.y));
        float sw=aaAt(uv+vec2(-t.x,t.y)), se=aaAt(uv+t);
        h = h*2.0+abs(nw+sw-2.0*w)+abs(ne+se-2.0*e);
        v = v*2.0+abs(nw+ne-2.0*n)+abs(sw+se-2.0*s);
    }
    bool horizontal=h>=v;
    float a=horizontal?n:w, b=horizontal?s:e;
    bool negative=abs(a-m)>=abs(b-m);
    float other=negative?a:b;
    highp vec2 normal=horizontal?vec2(0.0,t.y):vec2(t.x,0.0);
    if(negative) normal=-normal;
    highp vec2 tangent=horizontal?vec2(t.x,0.0):vec2(0.0,t.y);
    float mid=(m+other)*0.5, threshold=max(abs(other-m)*0.25,0.0001);
    highp vec2 base=uv+normal*0.5;
    float dn=1.0, dp=1.0;
    float en=aaAt(base-tangent)-mid, ep=aaAt(base+tangent)-mid;
    int steps=pc.aaMode==2u?7:3;
    for(int i=0;i<steps;i++) {
        bool left=abs(en)<threshold, right=abs(ep)<threshold;
        if(!left&&!right) break;
        float stepSize=i<2?1.0:2.0;
        if(left) {dn+=stepSize;en=aaAt(base-tangent*dn)-mid;}
        if(right){dp+=stepSize;ep=aaAt(base+tangent*dp)-mid;}
    }
    bool good=((dn<dp?en:ep)<0.0)!=(m<mid);
    float offset=good?max(0.0,0.5-min(dn,dp)/(dn+dp)):0.0;
    return textureLod(scene,uv+normal*offset,0.0).rgb;
}
// Symmetric, center-weighted shutter kernel; no history buffer or temporal feedback.
// The CPU supplies a bounded half-length in source UV. Uniform branch across the pass.
vec3 motionPair(highp vec2 uv, highp vec2 d) {
    return textureLod(scene, uv - d, 0.0).rgb + textureLod(scene, uv + d, 0.0).rgb;
}
vec3 cameraMotionBlur(highp vec2 uv, vec3 center) {
    highp vec2 d = pc.motionUv;
    vec3 filtered;
    if (pc.motionQuality == 1u) {
        filtered = center * 0.50 + motionPair(uv, d * 0.72) * 0.25;
    } else if (pc.motionQuality == 2u) {
        filtered = center * 0.32 + motionPair(uv, d * 0.36) * 0.22
                                + motionPair(uv, d * 0.86) * 0.12;
    } else {
        filtered = center * 0.26 + motionPair(uv, d * 0.28) * 0.19
                                + motionPair(uv, d * 0.62) * 0.12
                                + motionPair(uv, d) * 0.06;
    }
    return filtered;
}
void main() {
    highp vec2 uv = gl_FragCoord.xy * pc.invOutput;
    vec4 raw = textureLod(scene, uv, 0.0);
    vec3 c = raw.rgb;

    // Temporary developer proof. Exactly one texture sample.
    if ((pc.effects & 16u) != 0u) {
        c = clamp(c, 0.0, 1.0);
        if (pc.linearColor != 0u) c = sqrt(c);
        c = vec3(0.30 + c.r * 0.65, c.g * 0.14, 0.32 + c.b * 0.64);
        if (pc.linearColor != 0u) c *= c;
        outColor = vec4(c, raw.a);
        return;
    }

    if (pc.aaMode != 0u) c = edgeAA(uv, c);

    // Three bilinear taps around the center (120-degree distribution).
    // Detail and glow share them; no per-neighbor gamma conversion or textureSize.
    // Use source texels rather than output texels, including when scaling.
    if ((pc.effects & 6u) != 0u) {
        highp vec2 t = pc.invSource;
        vec3 a = textureLod(scene, uv + t * vec2(0.0, -1.20), 0.0).rgb;
        vec3 b = textureLod(scene, uv + t * vec2(1.03923, 0.60), 0.0).rgb;
        vec3 d = textureLod(scene, uv + t * vec2(-1.03923, 0.60), 0.0).rgb;
        vec3 avg = (a + b + d) * 0.33333334;
        float y = dot(c, LUMA);
        float mean = dot(avg, LUMA);
        if ((pc.effects & 4u) != 0u) {
            float ya = dot(a, LUMA), yb = dot(b, LUMA), yd = dot(d, LUMA);
            float lo = min(y, min(ya, min(yb, yd)));
            float hi = max(y, max(ya, max(yb, yd)));
            // Limit sharpening at hard edges; luma-only detail avoids colored halos.
            float gain = (pc.aaMode != 0u ? 0.22 : 0.36) * clamp(1.0 - (hi - lo) * 2.0, 0.12, 1.0);
            float detail = clamp((y - mean) * gain,
                                 max(-0.022, (lo - y) - 0.006),
                                 min(0.022, (hi - y) + 0.006));
            c += vec3(detail);
        }
        if ((pc.effects & 2u) != 0u) {
            // Local highlight diffusion, not an expensive wide-radius bloom.
            float knee = pc.linearColor != 0u ? 0.38 : 0.62;
            float bright = clamp((mean - knee) * (pc.linearColor != 0u ? 2.08333 : 2.94118), 0.0, 1.0);
            // Smooth knee, favor the surroundings of highlights over flat white.
            bright = bright * bright * (3.0 - 2.0 * bright);
            float strength = (pc.effects & 32u) != 0u ? 0.075 : 0.19;
            c += avg * (strength * bright * pc.nativeGlow) * max(vec3(0.0), 1.0 - c);
        }
    }

    if ((pc.effects & 128u) != 0u && pc.motionQuality != 0u) {
        // Keep the antialiasing and grade intact; soften the scene, never the HUD.
        c = mix(c, cameraMotionBlur(uv, raw.rgb), 0.78);
    }
    if ((pc.effects & 32u) != 0u) {
        vec3 glow = textureLod(bloomImage, uv, 0.0).rgb;
        c += glow * 0.40 * (1.0 - 0.50 * clamp(c, 0.0, 1.0));
    }
    if ((pc.effects & 64u) != 0u) {
        float gain = textureLod(exposureImage, vec2(0.5), 0.0).r;
        c += c * (gain - 1.0) * (1.0 - clamp(c, 0.0, 1.0));
    }
    c = clamp(c, 0.0, 1.0);
    // Convert only the center result, and only when the display format needs it.
    // Work in a perceptual approximation, not a second HDR tone mapper.
    if (pc.linearColor != 0u) c = sqrt(c);

    if ((pc.effects & 1u) != 0u) {
        float y = dot(c, LUMA);
        float mid = y * (1.0 - y);
        // Filmic S-curve on luminance, retaining local chromatic detail and endpoints.
        // Cinematic multiplier on the additional grade; native tone mapping is retained.
        const float globalGradeBoost = 1.40;
        float contrast = (y - 0.5) * mid * (0.86 * globalGradeBoost);
        // Moderate saturation in midtones; avoid clipped, neon highlights.
        float chroma = max(c.r,max(c.g,c.b))-min(c.r,min(c.g,c.b));
        // Native tone correction already colors the input. Its value may
        // modulate the extra grade, but must never cancel the global boost.
        float regionalWeight = mix(0.85, 1.0, clamp(pc.vividScale, 0.0, 1.0));
        float sat = 1.0 + globalGradeBoost * regionalWeight * (0.085 + 0.70 * mid * (1.0 - 0.65 * chroma));
        // Lift the middle tones gently while retaining black and white endpoints.
        c = vec3(y + contrast + 0.045 * mid * globalGradeBoost) + (c - vec3(y)) * sat;
        // Restrained cool shadows / warm highlights, zero at black and white.
        c += mid * globalGradeBoost * mix(vec3(-0.022, 0.004, 0.030),
                       vec3(0.039, 0.014, -0.027), y);
    }

    if ((pc.effects & 8u) != 0u) {
        highp vec2 q = uv * 2.0 - 1.0;
        float edge = clamp((dot(q,q) - 0.36) * 0.81, 0.0, 1.0);
        c *= 1.0 - 0.18 * edge * edge * (3.0 - 2.0 * edge);
    }

    c = clamp(c, 0.0, 1.0);
    if (pc.linearColor != 0u) c *= c;
    outColor = vec4(c, raw.a);
}
