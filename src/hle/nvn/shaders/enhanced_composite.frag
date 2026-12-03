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
} pc;
layout(location=0) out vec4 outColor;

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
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
            float gain = 0.42 * clamp(1.0 - (hi - lo) * 1.65, 0.16, 1.0);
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
            float strength = (pc.effects & 32u) != 0u ? 0.06 : 0.16;
            c += avg * (strength * bright) * max(vec3(0.0), 1.0 - c);
        }
    }

    if ((pc.effects & 32u) != 0u) {
        vec3 glow = textureLod(bloomImage, uv, 0.0).rgb;
        c += glow * 0.34 * (1.0 - 0.50 * clamp(c, 0.0, 1.0));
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
        float contrast = (y - 0.5) * mid * 0.78;
        // Moderate saturation in midtones; avoid clipped, neon highlights.
        float sat = 1.06 + 0.28 * mid;
        c = vec3(y + contrast) + (c - vec3(y)) * sat;
        // Restrained cool shadows / warm highlights, zero at black and white.
        c += mid * mix(vec3(-0.018, 0.002, 0.025),
                       vec3(0.031, 0.011, -0.023), y);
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
