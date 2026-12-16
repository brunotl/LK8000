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

#ifdef GL_OES_standard_derivatives
  #extension GL_OES_standard_derivatives : enable
#endif

precision highp float;

varying vec2 v_uv;

uniform sampler2D u_demSampler;
uniform sampler2D u_colorRampSampler;

// DEM bounds: min longitude, min latitude, longitude span, and latitude span.
uniform vec4 u_demBoundsCore;   // Core area currently visible in the viewport.
uniform vec4 u_demBoundsFull;   // Full area including padding.

// DEM and rendering parameters.
uniform vec2 u_demTexSize;
uniform vec2 u_invDemTexSize;
uniform vec3 u_sunVector;       // Normalized sun direction.
uniform bool u_doShading;
uniform vec2 u_tileHeightRange;
uniform float u_tileHeightSpan;
uniform float u_invGlobalHeightRange;

// Isoline parameters.
uniform bool u_showIsolines;
uniform float u_contourInterval;

uniform float u_autoContrast;
uniform float u_terrainWhiteness;
uniform float u_verticalExaggeration;

vec3 rgb2hsl(in vec3 c) {
    const float eps = 1.19209e-07;

    float cmin = min(c.r, min(c.g, c.b));
    float cmax = max(c.r, max(c.g, c.b));
    float cd = cmax - cmin;

    vec3 a = vec3(1.0 - step(eps, abs(cmax - c)));
    a = mix(vec3(a.x, 0.0, a.z), a, step(0.5, 2.0 - a.x - a.y));
    a = mix(vec3(a.x, a.y, 0.0), a, step(0.5, 2.0 - a.x - a.z));
    a = mix(vec3(a.x, a.y, 0.0), a, step(0.5, 2.0 - a.y - a.z));

    vec3 hsl;
    hsl.z = (cmax + cmin) / 2.0;
    hsl.y = mix(cd / max(cmax + cmin, eps), cd / max(2.0 - (cmax + cmin), eps), step(0.5, hsl.z));
    hsl.x = dot(vec3(0.0, 2.0, 4.0) + ((c.gbr - c.brg) / max(cd, eps)), a);
    hsl.x = (hsl.x + (1.0 - step(0.0, hsl.x)) * 6.0) / 6.0;
    return hsl;
}

vec3 hsl2rgb(in vec3 c) {
    vec3 rgb = clamp(abs(mod(c.x * 6.0 + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
    return c.z + c.y * (rgb - 0.5) * (1.0 - abs(2.0 * c.z - 1.0));
}

vec4 fetchDem(vec2 uv) {
    return texture2D(u_demSampler, uv);
}

bool ValidDem(vec4 dem) {
    return dem.rgb.b > 0.25;
}

float decodeMeters(vec4 s) {
    return u_tileHeightRange.x + s.a * u_tileHeightSpan;
}

void main() {
    // 1. Reconstruct the geographic coordinates of the fragment within the core area.
    vec2 geo = mix(u_demBoundsCore.xy, u_demBoundsCore.xy + u_demBoundsCore.zw, v_uv);

    // 2. Convert geographic coordinates to texture coordinates in the padded DEM.
    vec2 demUV = (geo - u_demBoundsFull.xy) / u_demBoundsFull.zw;

    // 3. Sample the height and encoded normal from the DEM texture.
    vec4 demSample = fetchDem(demUV);

    if (!ValidDem(demSample)) {
        discard; // Ignore invalid terrain samples.
        return;
    }

    // 4. Decode the height and normalize it for color-ramp sampling.
    float globalHeight = decodeMeters(demSample);

    float globalHeightNorm = globalHeight * u_invGlobalHeightRange;
    globalHeightNorm = clamp(globalHeightNorm, 0.0, 1.0);

    vec3 terrainColor = texture2D(u_colorRampSampler, vec2(globalHeightNorm, 0.5)).rgb;

    // 5. Apply terrain shading.
    if (u_doShading) {
        // Decode the normal, which is stored in the RGB channels.
        vec3 normal = demSample.rgb * 2.0 - 1.0;
        normal.z /= u_verticalExaggeration;
        normal = normalize(normal);

        // Calculate illumination from the normal and sun direction.
        float illumination = dot(normal, u_sunVector);
        float vTex = (illumination * u_autoContrast * 0.5 + 0.5);

        // Sample the shaded row of the color ramp.
        terrainColor = texture2D(u_colorRampSampler, vec2(globalHeightNorm, vTex)).rgb;

        // Apply terrain whiteness in HSL space.
        if (u_terrainWhiteness != 1.) {
            vec3 hsl = rgb2hsl(terrainColor);
            hsl.z *= u_terrainWhiteness;
            terrainColor = hsl2rgb(hsl);
        }
    }

    // 6. Render isolines using a cell-based interpolation.
    if (u_showIsolines && abs(globalHeight) > 1.0) {
        // Locate the continuous texel position and its local cell coordinates.
        vec2 texel = demUV * u_demTexSize - 0.5;
        vec2 cell = floor(texel);
        vec2 f = fract(texel);

        // Select the nearest contour level.
        float level = floor(globalHeight / u_contourInterval + 0.5) * u_contourInterval;

        // Sample the four cell corners at exact texel centers.
        vec4 s00 = fetchDem((cell + vec2(0.5, 0.5)) * u_invDemTexSize);
        vec4 s10 = fetchDem((cell + vec2(1.5, 0.5)) * u_invDemTexSize);
        vec4 s01 = fetchDem((cell + vec2(0.5, 1.5)) * u_invDemTexSize);
        vec4 s11 = fetchDem((cell + vec2(1.5, 1.5)) * u_invDemTexSize);

        if (ValidDem(s00) && ValidDem(s10) && ValidDem(s01) && ValidDem(s11)) {

            const float u_lineWidthPixels = 0.5;
            const float u_lineIntensity = 1.0;

            // Calculate signed height differences relative to the contour level.
            float h00 = decodeMeters(s00);
            float h10 = decodeMeters(s10);
            float h01 = decodeMeters(s01);
            float h11 = decodeMeters(s11);

            float hMin = min(min(h00, h10), min(h01, h11));
            float hMax = max(max(h00, h10), max(h01, h11));
            float k0 = floor(hMin / u_contourInterval) + 1.0;
            float k1 = floor(hMax / u_contourInterval);

            float level = k0 * u_contourInterval; // premier candidat

            float g00 = h00 - level;
            float g10 = h10 - level;
            float g01 = h01 - level;
            float g11 = h11 - level;

            float gx = ((g10 + g11) - (g00 + g01)) * 0.5;
            float gy = ((g01 + g11) - (g00 + g10)) * 0.5;

            // gradient plancher = 1 pas de quantification par texel :
            // un plateau 8 bits n'est plus une "pente nulle + g=0"
            float qStep = u_tileHeightSpan / 255.0;
            float grad  = max(length(vec2(gx, gy)), qStep);

            // Interpolate the signed height value within the cell.
            float g = mix(mix(g00, g10, f.x), mix(g01, g11, f.x), f.y);
            float distTexels = min(abs(g) / grad, 1.0);   // clamp : valide dans la cellule seulement


#ifdef GL_OES_standard_derivatives
            float texelsPerPixel = max(fwidth(texel.x), fwidth(texel.y));

            // Convert the distance from texels to pixels.
            float distPixels = distTexels / max(texelsPerPixel, 1e-4);

            // Fade contours when several texels cover each pixel.
            float fade = 1.0 - smoothstep(1.0, 3.0, texelsPerPixel);
#else
            // todo: implement proper distance to contour in pixels when derivatives are 
            // not available using uniform values for texel size
            float distPixels = distTexels;
            float fade = 1.0;
#endif

            // Render an antialiased line with a constant width in pixels.
            float line = 1.0 - smoothstep(u_lineWidthPixels * 0.5,
                                        u_lineWidthPixels * 1.5, distPixels);

            vec3 lineColor = texture2D(u_colorRampSampler, vec2(globalHeightNorm, 0.0)).rgb;
            terrainColor = mix(terrainColor, lineColor, line * u_lineIntensity * fade);
        }
    }
    gl_FragColor = vec4(terrainColor, 1.0);
}

)glsl";

#endif  // _MapDraw_shaders_terrain_fragment_hpp_
