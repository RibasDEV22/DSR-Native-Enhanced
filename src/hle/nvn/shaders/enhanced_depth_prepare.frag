#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D scene;
layout(set=0,binding=1) uniform sampler2D depthImage;
layout(push_constant) uniform Params { uint effects; float invW; float invH; float srcW; float srcH; } pc;
layout(location=0) out vec4 outColor;
highp float zAt(highp vec2 p) { return textureLod(depthImage, p, 0.0).r; }
highp float relativeDepth(highp float z, highp float other) {
    return abs(z-other)/max(1.0-z, 0.002);
}
float coc(highp float z, highp float focus) {
    if(focus>=0.9999 || z>=0.9999) return 0.0;
    return smoothstep(0.18, 1.5, relativeDepth(focus,z));
}
void main() {
    highp vec2 uv=gl_FragCoord.xy*vec2(pc.invW,pc.invH);
    highp vec2 t=vec2(pc.srcW,pc.srcH);
    highp float z=zAt(uv);
    vec3 center=textureLod(scene,uv,0.0).rgb;
    float ao=1.0;
    if ((pc.effects&1u)!=0u && z<0.9999) {
        float occ=0.0;
        // Depth-relative, bounded contact shading. This is not calibrated GTAO.
        const vec2 dirs[4]=vec2[](vec2(1,0),vec2(0,1),vec2(0.707,0.707),vec2(-0.707,0.707));
        for(int i=0;i<4;i++) {
            highp vec2 delta=dirs[i]*t*(i<2?3.0:6.0);
            highp float a=(z-zAt(uv+delta))/max(1.0-z,0.002);
            highp float b=(z-zAt(uv-delta))/max(1.0-z,0.002);
            // Suppress steep discontinuities to limit foreground silhouettes.
            occ+=smoothstep(0.007,0.07,a)*(1.0-smoothstep(0.12,0.4,a));
            occ+=smoothstep(0.007,0.07,b)*(1.0-smoothstep(0.12,0.4,b));
        }
        ao=1.0-occ*0.048;
    }
    vec3 blur=center;
    if ((pc.effects&2u)!=0u) {
        highp float focus=zAt(vec2(0.5));
        float c=coc(z,focus);
        if(c>0.025) {
            highp vec2 r=t*(1.0+5.0*c);
            const vec2 dirs[4]=vec2[](vec2(1,0),vec2(0,1),vec2(-1,0),vec2(0,-1));
            vec3 sum=center*2.0;
            float weight=2.0;
            for(int i=0;i<4;i++) {
                highp vec2 p=uv+dirs[i]*r;
                float w=1.0-smoothstep(0.035,0.25,relativeDepth(z,zAt(p)));
                sum+=textureLod(scene,p,0.0).rgb*w;
                weight+=w;
            }
            blur=sum/weight;
        }
    }
    outColor=vec4(blur,ao);
}
