#version 450
// FSR 1 RCAS (robust contrast adaptive sharpening), after AMD FidelityFX FSR 1.0 (MIT), on an image of the target's
// size (the scene stage of runtime/src/nvn/nvn_aa.cpp, after EASU or alone): a.x the sharpness constant exp2(-stops).
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform P {
    vec4 a;
    vec4 b;
    vec4 c;
    vec4 d;
} p;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

void main() {
    ivec2 sz = textureSize(src, 0);
    ivec2 ip = ivec2(gl_FragCoord.xy);
    vec3 b = texelFetch(src, clamp(ip + ivec2(0, -1), ivec2(0), sz - 1), 0).rgb;
    vec3 d = texelFetch(src, clamp(ip + ivec2(-1, 0), ivec2(0), sz - 1), 0).rgb;
    vec4 e4 = texelFetch(src, ip, 0);
    vec3 e = e4.rgb;
    vec3 f = texelFetch(src, clamp(ip + ivec2(1, 0), ivec2(0), sz - 1), 0).rgb;
    vec3 h = texelFetch(src, clamp(ip + ivec2(0, 1), ivec2(0), sz - 1), 0).rgb;
    vec3 mn4 = min(min(b, d), min(f, h));
    vec3 mx4 = max(max(b, d), max(f, h));
    vec3 hitMin = min(mn4, e) / (4.0 * max(mx4, vec3(1e-5)));
    vec3 hitMax = (1.0 - max(mx4, e)) / (4.0 * mn4 - 4.0);
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * p.a.x;
    color = vec4(((b + d + f + h) * lobe + e) / (4.0 * lobe + 1.0), e4.a);
}
