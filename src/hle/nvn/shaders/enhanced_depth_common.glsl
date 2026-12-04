// Conventional perspective depth (clear=1). Until the game projection is
// decoded, reciprocal depth is only a distance proxy, not a world-space unit.
highp float depthAt(highp vec2 uv) {
    highp ivec2 size=textureSize(depthImage,0);
    highp ivec2 p=clamp(ivec2(floor(uv*vec2(size))),ivec2(0),size-1);
    return clamp(texelFetch(depthImage,p,0).r,0.0,1.0);
}
highp float invDistance(highp float z) { return max(1.0-z,0.0000005); }
bool sky(highp float z) { return z>=0.9999995; }
highp float depthDifference(highp float a,highp float b) {
    highp float x=invDistance(a),y=invDistance(b);
    return abs(x-y)/max(x,y);
}
// Cinematic far DOF: native activation and strength remain authoritative.
// The launcher adds its own fixed camera-relative background ramp, not screen
// center autofocus. Near defocus is intentionally suppressed to keep gameplay
// subjects and nearby scenery sharp. Both passes use the same CoC.
float circleOfConfusion(highp float z) {
    const highp float farBoost=1.55; // +35% relative to the previous 1.15
    if((pc.nativeValid&2u)!=0u) {
        highp float distance=pc.clipNear*pc.clipFar/max(pc.clipNear+(pc.clipFar-pc.clipNear)*(1.0-z),0.000001);
        highp float nativeFar=smoothstep(pc.farBegin,pc.farEnd,distance);
        // Existing live focus choice controls the supplemental launcher ramp
        // even with native data available. It cannot enable an effect the
        // game disabled or override zero native far intensity.
        highp float focusScale=clamp(0.018/max(pc.focusQ,0.000001),0.65,2.0);
        highp float protectedForeground=smoothstep(6.0,12.0,distance);
        highp float background=smoothstep(12.0*focusScale,42.0*focusScale,distance);
        highp float farCoC=max(nativeFar,0.75*background)*pc.farStrength;
        return float(clamp(farCoC*farBoost,0.0,1.0)*protectedForeground);
    }
    // Preserve stable reciprocal-depth fallback if camera/area data is missing.
    highp float ratio=invDistance(z)/max(pc.focusQ,0.000001);
    highp float foreground=1.0-smoothstep(0.60,0.95,ratio);
    return float(clamp((1.0-smoothstep(0.15,0.82,ratio))*1.35,0.0,1.0)*foreground);
}
// One-sided depth rejection protects nearer geometry in background blur,
// including a sky pixel sampling across a solid object's silhouette.
float backgroundSampleWeight(highp float centerQ,highp float otherQ) {
    return 1.0-smoothstep(1.25,2.75,otherQ/max(centerQ,0.0000005));
}
// Larger projected footprint nearby, progressively fade distant occlusion.
highp float aoDistanceWeight(highp float q) {
    return smoothstep(0.0012,0.009,q);
}
