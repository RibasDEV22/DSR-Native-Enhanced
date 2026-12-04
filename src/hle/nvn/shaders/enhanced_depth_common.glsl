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
// Fixed reciprocal-depth focus. Never sample a changing screen-space target.
// Far blur ramps monotonically with distance, and near geometry stays sharp.
float circleOfConfusion(highp float z) {
    if((pc.nativeValid&2u)!=0u) {
        highp float distance=pc.clipNear*pc.clipFar/max(pc.clipNear+(pc.clipFar-pc.clipNear)*(1.0-z),0.000001);
        highp float farCoC=smoothstep(pc.farBegin,pc.farEnd,distance)*pc.farStrength;
        highp float nearCoC=0.0;
        if(pc.nearBegin>pc.nearEnd+0.001)
            nearCoC=(1.0-smoothstep(pc.nearEnd,pc.nearBegin,distance))*pc.nearStrength;
        return clamp(max(farCoC,nearCoC)*1.15,0.0,1.0);
    }
    highp float ratio=invDistance(z)/max(pc.focusQ,0.000001);
    return 1.0-smoothstep(0.20,0.82,ratio);
}
// Larger projected footprint nearby, progressively fade distant occlusion.
highp float aoDistanceWeight(highp float q) {
    return smoothstep(0.0012,0.009,q);
}
