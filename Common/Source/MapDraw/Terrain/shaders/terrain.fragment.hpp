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

uniform vec4 u_demBoundsCore;   // minLon, minLat, lonSpan, latSpan (core, visible)
uniform vec4 u_demBoundsFull;   // minLon, minLat, lonSpan, latSpan (full with padding)
uniform vec3 u_sunVector;       // normalized sun direction
uniform bool u_doShading;
uniform vec2 u_tileHeightRange;
uniform vec2 u_globalHeightRange;

// Isoline uniforms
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

void main() {

    // 1) reconstruct geographic coordinate for the fragment (core area)
    vec2 geo = mix(u_demBoundsCore.xy, u_demBoundsCore.xy + u_demBoundsCore.zw, v_uv);

    // 2) convert geo -> DEM texture UV (full bounds include padding)
    vec2 demUV = (geo - u_demBoundsFull.xy) / u_demBoundsFull.zw;

    // 3) sample height and normal from texture
    vec4 demSample = texture2D(u_demSampler, demUV);
    if (demSample == vec4(0.0, 0.0, 0.0, 0.0)) {
        discard; // ignore invalid terrain samples
        return;
    }

    float heightNorm = demSample.a;
    float tileHeight = u_tileHeightRange.x + heightNorm * (u_tileHeightRange.y - u_tileHeightRange.x);
    float globalHeight = tileHeight - u_globalHeightRange.x;
    float globalHeightNorm = globalHeight / (u_globalHeightRange.y - u_globalHeightRange.x);
    globalHeightNorm = clamp(globalHeightNorm, 0.0, 1.0);

    vec3 finalColor = texture2D(u_colorRampSampler, vec2(globalHeightNorm, 0.5)).rgb;

    // 4) shading
    if (u_doShading) {
        // normal is pre-calculated, decode from texture
        vec3 normal = demSample.rgb * 2.0 - 1.0;
        normal.z /= u_verticalExaggeration;
        normal = normalize(normal);
        // calculate illumination
        float illumination = dot(normal, u_sunVector);
        float vTex = (illumination * u_autoContrast * 0.5 + 0.5);

        // Sample color ramp texture
        finalColor = texture2D(u_colorRampSampler, vec2(globalHeightNorm, vTex)).rgb;

        // Apply whiteness
        if (u_terrainWhiteness != 1.) {
            vec3 hsl = rgb2hsl(finalColor);
            hsl.z *= u_terrainWhiteness;             
            finalColor = hsl2rgb(hsl);
        }
    }

#ifdef GL_OES_standard_derivatives
    if (u_showIsolines && globalHeight > 10.0) {
        // only draw isoline if terrain altitude is > 10.0m to avoid artifact on coastlines

        // TODO : transform this constants in a uniforms if need to be calculted cpu side using screen DPI
        float u_lineWidthPixels = 1.0; 
        float u_lineIntensity = 1.0;

        // Calculate how fast height changes per pixel
        float gradientMagnitude = fwidth(globalHeight);

        // Calculate distance to nearest contour line
        float contourPhase = fract(globalHeight / u_contourInterval);
        float lineDistance = min(contourPhase, 1.0 - contourPhase) * u_contourInterval;
            
            // Convert to screen space: distance in pixels = distance in height / gradient
        float lineDistancePixels = lineDistance / max(gradientMagnitude, 0.0001);

        // Create antialiased line
        float line = 1.0 - smoothstep(u_lineWidthPixels * 0.5, u_lineWidthPixels * 1.5, lineDistancePixels);
        
        // Blend line with terrain color
        vec3 lineColor = texture2D(u_colorRampSampler, vec2(globalHeightNorm, 0)).rgb;
        finalColor = mix(finalColor, lineColor, line * u_lineIntensity);
    }
#else
    // contour lines disabled if "GL_OES_standard_derivatives" not available
    // TODO : check if fallback is needed...
#endif

    gl_FragColor = vec4(finalColor, 1.0);
}

)glsl";

#endif  // _MapDraw_shaders_terrain_fragment_hpp_
