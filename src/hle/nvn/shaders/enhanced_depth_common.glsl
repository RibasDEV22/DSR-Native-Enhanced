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
// Signed CoC: negative = near defocus, positive = far defocus.
// Both passes share the same depth and optical response. The game enable
// mask is still authoritative; launcher tuning only applies while DOF runs.
float signedCircleOfConfusion(highp float z) {
    const highp float farBoost=1.55;
    if((pc.nativeValid&2u)!=0u) {
        highp float distance=pc.clipNear*pc.clipFar/max(pc.clipNear+(pc.clipFar-pc.clipNear)*(1.0-z),0.000001);
        highp float nativeFar=smoothstep(pc.farBegin,pc.farEnd,distance);
        highp float focusScale=clamp(0.018/max(pc.focusQ,0.000001),0.65,2.0);
        highp float protectedForeground=smoothstep(6.0,12.0,distance);
        highp float background=smoothstep(12.0*focusScale,42.0*focusScale,distance);
        highp float farCoC=clamp(max(nativeFar,0.75*background)*pc.farStrength*farBoost,0.0,1.0)*protectedForeground;
        highp float nativeNear=0.0;
        if(pc.nearBegin>pc.nearEnd+0.001)
            nativeNear=(1.0-smoothstep(pc.nearEnd,pc.nearBegin,distance))*pc.nearStrength;
        // The supplemental near ramp is confined to very close geometry.
        // Keep normal gameplay subjects sharp and avoid center autofocus.
        highp float closeEnd=max(0.65,pc.clipNear*2.0);
        highp float closeBegin=max(3.0,pc.clipNear*6.0);
        highp float closeCoC=0.90*(1.0-smoothstep(closeEnd,closeBegin,distance));
        highp float nearCoC=clamp(max(nativeNear*1.25,closeCoC),0.0,1.0);
        return float(nearCoC>farCoC?-nearCoC:farCoC);
    }
    // Stable fallback for builds/frames without validated native parameters.
    highp float ratio=invDistance(z)/max(pc.focusQ,0.000001);
    highp float foreground=1.0-smoothstep(0.60,0.95,ratio);
    highp float farCoC=clamp((1.0-smoothstep(0.15,0.82,ratio))*1.35,0.0,1.0)*foreground;
    highp float nearCoC=0.90*smoothstep(2.8,6.0,ratio);
    return float(nearCoC>farCoC?-nearCoC:farCoC);
}
// Reject cross-layer color bleeding: foreground cannot borrow distant color,
// and background cannot borrow foreground silhouettes. Preserve same-side blur.
float dofSampleWeight(highp float centerQ,highp float otherQ,float centerCoC) {
    highp float ratio=centerCoC<0.0?centerQ/max(otherQ,0.0000005):otherQ/max(centerQ,0.0000005);
    return 1.0-smoothstep(1.25,2.75,ratio);
}
// Larger projected footprint nearby, progressively fade distant occlusion.
highp float aoDistanceWeight(highp float q) {
    return smoothstep(0.0012,0.009,q);
}
