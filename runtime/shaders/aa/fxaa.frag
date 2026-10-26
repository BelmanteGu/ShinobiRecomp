#version 450
// FXAA 3.11 (Timothy Lottes, NVIDIA), PC quality path, preset 15 (8 search steps), ported to GLSL for the scene stage
// of runtime/src/nvn/nvn_aa.cpp. Same algorithm and constants as Fxaa3_11.h (FXAA_PC=1, FXAA_QUALITY__PRESET 15);
// luma is computed from the colour (no alpha luma pre-pass).
//   a.xy  1 / source size;  a.z subpix (0 off .. 1 soft);  a.w edge threshold (0.333 fast .. 0.063 slow)
//   b.x   edge threshold min (0.0833 .. 0.0312);  b.y 1 when the view returns linear values (sRGB view: luma of sqrt)
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform P {
    vec4 a;
    vec4 b;
    vec4 c;
    vec4 d;
} p;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

float lum(vec3 c) {
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    return p.b.y > 0.5 ? sqrt(max(l, 0.0)) : l;
}
float LS(vec2 q) { return lum(textureLod(src, q, 0.0).rgb); }

const int kSteps = 8;
const float kStep[8] = float[8](1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 12.0);

void main() {
    vec2 pos = uv;
    vec2 rcp = p.a.xy;
    vec4 rgbyM = textureLod(src, pos, 0.0);
    float lumaM = lum(rgbyM.rgb);
    float lumaS = lum(textureLodOffset(src, pos, 0.0, ivec2(0, 1)).rgb);
    float lumaE = lum(textureLodOffset(src, pos, 0.0, ivec2(1, 0)).rgb);
    float lumaN = lum(textureLodOffset(src, pos, 0.0, ivec2(0, -1)).rgb);
    float lumaW = lum(textureLodOffset(src, pos, 0.0, ivec2(-1, 0)).rgb);
    float maxSM = max(lumaS, lumaM), minSM = min(lumaS, lumaM);
    float maxESM = max(lumaE, maxSM), minESM = min(lumaE, minSM);
    float maxWN = max(lumaN, lumaW), minWN = min(lumaN, lumaW);
    float rangeMax = max(maxWN, maxESM), rangeMin = min(minWN, minESM);
    float range = rangeMax - rangeMin;
    if (range < max(p.b.x, rangeMax * p.a.w)) {
        color = rgbyM;
        return;
    }
    float lumaNW = lum(textureLodOffset(src, pos, 0.0, ivec2(-1, -1)).rgb);
    float lumaSE = lum(textureLodOffset(src, pos, 0.0, ivec2(1, 1)).rgb);
    float lumaNE = lum(textureLodOffset(src, pos, 0.0, ivec2(1, -1)).rgb);
    float lumaSW = lum(textureLodOffset(src, pos, 0.0, ivec2(-1, 1)).rgb);
    float lumaNS = lumaN + lumaS, lumaWE = lumaW + lumaE;
    float subpixRcpRange = 1.0 / range;
    float subpixNSWE = lumaNS + lumaWE;
    float edgeHorz1 = -2.0 * lumaM + lumaNS, edgeVert1 = -2.0 * lumaM + lumaWE;
    float lumaNESE = lumaNE + lumaSE, lumaNWNE = lumaNW + lumaNE;
    float edgeHorz2 = -2.0 * lumaE + lumaNESE, edgeVert2 = -2.0 * lumaN + lumaNWNE;
    float lumaNWSW = lumaNW + lumaSW, lumaSWSE = lumaSW + lumaSE;
    float edgeHorz4 = abs(edgeHorz1) * 2.0 + abs(edgeHorz2), edgeVert4 = abs(edgeVert1) * 2.0 + abs(edgeVert2);
    float edgeHorz3 = -2.0 * lumaW + lumaNWSW, edgeVert3 = -2.0 * lumaS + lumaSWSE;
    float edgeHorz = abs(edgeHorz3) + edgeHorz4, edgeVert = abs(edgeVert3) + edgeVert4;
    float subpixNWSWNESE = lumaNWSW + lumaNESE;
    float lengthSign = rcp.x;
    bool horzSpan = edgeHorz >= edgeVert;
    float subpixA = subpixNSWE * 2.0 + subpixNWSWNESE;
    if (!horzSpan) lumaN = lumaW;
    if (!horzSpan) lumaS = lumaE;
    if (horzSpan) lengthSign = rcp.y;
    float subpixB = subpixA * (1.0 / 12.0) - lumaM;
    float gradientN = lumaN - lumaM, gradientS = lumaS - lumaM;
    float lumaNN = lumaN + lumaM, lumaSS = lumaS + lumaM;
    bool pairN = abs(gradientN) >= abs(gradientS);
    float gradient = max(abs(gradientN), abs(gradientS));
    if (pairN) lengthSign = -lengthSign;
    float subpixC = clamp(abs(subpixB) * subpixRcpRange, 0.0, 1.0);
    vec2 posB = pos;
    vec2 offNP = vec2(horzSpan ? rcp.x : 0.0, horzSpan ? 0.0 : rcp.y);
    if (!horzSpan) posB.x += lengthSign * 0.5;
    if (horzSpan) posB.y += lengthSign * 0.5;
    vec2 posN = posB - offNP * kStep[0], posP = posB + offNP * kStep[0];
    float subpixD = -2.0 * subpixC + 3.0;
    float subpixE = subpixC * subpixC;
    if (!pairN) lumaNN = lumaSS;
    float gradientScaled = gradient * (1.0 / 4.0);
    float lumaMM = lumaM - lumaNN * 0.5;
    float subpixF = subpixD * subpixE;
    bool lumaMLTZero = lumaMM < 0.0;
    float lumaEndN = LS(posN) - lumaNN * 0.5, lumaEndP = LS(posP) - lumaNN * 0.5;
    bool doneN = abs(lumaEndN) >= gradientScaled, doneP = abs(lumaEndP) >= gradientScaled;
    if (!doneN) posN -= offNP * kStep[1];
    if (!doneP) posP += offNP * kStep[1];
    for (int i = 2; i < kSteps && (!doneN || !doneP); i++) {
        if (!doneN) lumaEndN = LS(posN) - lumaNN * 0.5;
        if (!doneP) lumaEndP = LS(posP) - lumaNN * 0.5;
        doneN = abs(lumaEndN) >= gradientScaled;
        doneP = abs(lumaEndP) >= gradientScaled;
        if (!doneN) posN -= offNP * kStep[i];
        if (!doneP) posP += offNP * kStep[i];
    }
    float dstN = horzSpan ? pos.x - posN.x : pos.y - posN.y;
    float dstP = horzSpan ? posP.x - pos.x : posP.y - pos.y;
    bool goodSpanN = (lumaEndN < 0.0) != lumaMLTZero;
    bool goodSpanP = (lumaEndP < 0.0) != lumaMLTZero;
    float spanLengthRcp = 1.0 / (dstP + dstN);
    bool directionN = dstN < dstP;
    float dst = min(dstN, dstP);
    bool goodSpan = directionN ? goodSpanN : goodSpanP;
    float subpixG = subpixF * subpixF;
    float pixelOffset = dst * (-spanLengthRcp) + 0.5;
    float subpixH = subpixG * p.a.z;
    float pixelOffsetSubpix = max(goodSpan ? pixelOffset : 0.0, subpixH);
    if (!horzSpan) pos.x += pixelOffsetSubpix * lengthSign;
    if (horzSpan) pos.y += pixelOffsetSubpix * lengthSign;
    color = vec4(textureLod(src, pos, 0.0).rgb, rgbyM.a);
}
