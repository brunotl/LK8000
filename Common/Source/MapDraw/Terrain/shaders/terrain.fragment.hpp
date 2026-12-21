/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   terrain.fragment.hpp
 * Author: Bruno de Lacheisserie
 */

#ifndef _MapDraw_shaders_terrain_fragment_hpp_
#define _MapDraw_shaders_terrain_fragment_hpp_

inline constexpr const char terrain_fragment_shader[] = R"glsl(

precision highp float;

varying vec2 v_demUV;

varying vec2 v_tapL;
varying vec2 v_tapR;
varying vec2 v_tapD;
varying vec2 v_tapU;

uniform sampler2D u_demSampler;         // LINEAR, no mipmaps, CLAMP_TO_EDGE
uniform sampler2D u_colorRampSampler;

uniform vec2  u_demUvScale;             // core.zw / full.zw
uniform vec2  u_demUvOffset;            // (core.xy - full.xy) / full.zw
uniform vec2  u_demTexSize;
uniform vec2  u_invDemTexSize;
uniform vec3  u_sunVector;
uniform bool  u_doShading;
uniform float u_tileHeightMin;          // u_tileHeightRange.x
uniform float u_tileHeightSpan;
uniform float u_globalHeightMin;
uniform float u_invGlobalHeightRange;

uniform bool  u_showIsolines;           // false when contourFade == 0 or interval <= 0
uniform float u_contourInterval;
uniform float u_invContourInterval;
uniform float u_contourFade;

uniform float u_autoContrast;
uniform vec2  u_slopeScale;             // verticalExaggeration / texelWorldSize
uniform float u_texelsPerPixel;
uniform float u_shadeRadius;            // clamped to tile padding
uniform float u_invShadeRadius;         // 0.5 / R, computed on the CPU

float decodeMeters(vec4 s) {
    return u_tileHeightMin
         + s.r * u_tileHeightSpan
         + (s.g - 0.5) * (u_tileHeightSpan * (1.0 / 255.0));
}

float tapMeters(vec2 uv, float fallback) {
    vec4 s = texture2D(u_demSampler, uv);
    return (s.b > 0.999) ? decodeMeters(s) : fallback;
}

void main() {

    vec4 s = texture2D(u_demSampler, v_demUV);
    if (s.b < 0.999) discard;

    float h;
    if (u_showIsolines) {
        vec2 t = v_demUV * u_demTexSize - 0.5;
        vec2 c = floor(t);
        vec2 f = t - c;
        vec2 base = (c + 0.5) * u_invDemTexSize;

        vec4 s00 = texture2D(u_demSampler, base);
        vec4 s10 = texture2D(u_demSampler, base + vec2(u_invDemTexSize.x, 0.0));
        vec4 s01 = texture2D(u_demSampler, base + vec2(0.0, u_invDemTexSize.y));
        vec4 s11 = texture2D(u_demSampler, base + u_invDemTexSize);

        // corners are exact texels, so a plain threshold is enough here
        if (s00.b < 0.5 || s10.b < 0.5 || s01.b < 0.5 || s11.b < 0.5) discard;

        float h00 = decodeMeters(s00), h10 = decodeMeters(s10);
        float h01 = decodeMeters(s01), h11 = decodeMeters(s11);
        h = mix(mix(h00, h10, f.x), mix(h01, h11, f.x), f.y);
    } else {
        vec4 s = texture2D(u_demSampler, v_demUV);
        if (s.b < 0.999) discard;
        h = decodeMeters(s);
    }
    float hNorm = clamp((h - u_globalHeightMin) * u_invGlobalHeightRange, 0.0, 1.0);

    vec2 d = vec2(0.0);
    if (u_doShading || u_showIsolines) {
        float hL = tapMeters(v_tapL, h);
        float hR = tapMeters(v_tapR, h);
        float hD = tapMeters(v_tapD, h);
        float hU = tapMeters(v_tapU, h);
        d = vec2(hR - hL, hU - hD) * u_invShadeRadius;
    }

    float vTex = 0.5;
    if (u_doShading) {
        vec3 n = normalize(vec3(d * u_slopeScale, 1.0));
        float ill = dot(n, u_sunVector) - u_sunVector.z;
        vTex = clamp(ill * u_autoContrast * 0.5 + 0.5, 0.0, 1.0);
    }
    vec3 color = texture2D(u_colorRampSampler, vec2(hNorm, vTex)).rgb;  // whiteness baked in ramp

    if (u_showIsolines && abs(h) > 1.0) {
        float phase = fract(h * u_invContourInterval);
        float distM = min(phase, 1.0 - phase) * u_contourInterval;
        float mPerPx = max(length(d) * u_texelsPerPixel, 1e-3);

        float lineWidth = 0.6;
        float line = 1.0 - smoothstep(0.5 * lineWidth, 0.5 * lineWidth + 0.6, distM / mPerPx);
        line *= smoothstep(0.02, 0.1, mPerPx) * u_contourFade;

        if (line > 0.0) {
            vec3 lineColor = texture2D(u_colorRampSampler, vec2(hNorm, 0.0)).rgb;
            color = mix(color, lineColor, line);
        }
    }

    gl_FragColor = vec4(color, 1.0);
}

)glsl";

#endif  // _MapDraw_shaders_terrain_fragment_hpp_
