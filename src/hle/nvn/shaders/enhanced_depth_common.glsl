// Shared conventional perspective-depth approximation (clear=1).
// 1-z is proportional to reciprocal view distance for a distant far plane.
// Keep depth math high precision; do not clamp away the useful far-depth range.
highp float depthAt(highp vec2 uv) {
    return clamp(textureLod(depthImage, uv, 0.0).r, 0.0, 1.0);
}
highp float invDistance(highp float z) { return max(1.0-z, 0.0000005); }
bool sky(highp float z) { return z >= 0.9999995; }
highp float depthDifference(highp float a, highp float b) {
    highp float x=invDistance(a), y=invDistance(b);
    return abs(x-y)/max(x,y);
}
highp float focusDepth() {
    // Median of a small region around the center, biased slightly downward
    // toward the character. Reject clear-depth samples; stable for a single sky tap.
    highp float a=depthAt(vec2(0.50,0.50));
    highp float b=depthAt(vec2(0.47,0.56));
    highp float c=depthAt(vec2(0.53,0.56));
    highp float mid=max(min(a,b),min(max(a,b),c));
    return sky(mid)?min(a,min(b,c)):mid;
}
float circleOfConfusion(highp float z, highp float focus) {
    if(sky(focus)) return 0.0;
    highp float ratio=invDistance(z)/invDistance(focus);
    // Same near/far CoC in both passes; leave a useful in-focus band.
    return ratio>1.0?smoothstep(0.22,1.25,ratio-1.0):
                    smoothstep(0.16,0.82,1.0-ratio);
}
