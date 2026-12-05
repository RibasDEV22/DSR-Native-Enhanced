#version 450
precision mediump float;
layout(set=0,binding=0) uniform sampler2D generatedWorld;
layout(set=0,binding=1) uniform sampler2D cleanWorld;
layout(set=0,binding=2) uniform sampler2D currentWithHud;
layout(push_constant) uniform Params { highp vec2 invSource; } pc;
layout(location=0) out vec4 outColor;
float difference(highp vec2 uv) {
    vec3 d=abs(textureLod(currentWithHud,uv,0.0).rgb-textureLod(cleanWorld,uv,0.0).rgb);
    return max(d.r,max(d.g,d.b));
}
void main() {
    highp vec2 uv=gl_FragCoord.xy*pc.invSource;
    vec4 finalColor=textureLod(currentWithHud,uv,0.0);
    vec4 world=textureLod(generatedWorld,uv,0.0);
    float diff=difference(uv);
    // Preserve the actual composited HUD, including fine outlines and antialiasing.
    // An unknown blend cannot be exactly uncomposited: prefer current pixels.
    if(diff>0.012) {outColor=finalColor;return;}
    float border=max(max(difference(uv+vec2(pc.invSource.x,0.0)),difference(uv-vec2(pc.invSource.x,0.0))),
                     max(difference(uv+vec2(0.0,pc.invSource.y)),difference(uv-vec2(0.0,pc.invSource.y))));
    float hud=smoothstep(0.0015,0.012,diff);
    hud=max(hud,0.80*smoothstep(0.008,0.04,border));
    outColor=vec4(mix(world.rgb,finalColor.rgb,hud),finalColor.a);
}
