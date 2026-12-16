/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   terrain.vertex.hpp
 * Author: Bruno de Lacheisserie
 */

#ifndef _MapDraw_shaders_terrain_vertex_hpp_
#define _MapDraw_shaders_terrain_vertex_hpp_

inline constexpr const char terrain_vertex_shader[] = R"glsl(

attribute vec2 position;   // Screen-space or local vertex position (from C++)
attribute vec2 a_uv;       // Tile-local texture coordinate [0..1]

uniform mat4 u_projection; // Projection matrix (map → clip-space)
uniform vec2 u_translate;  // Per-tile translation in projected units

uniform vec2 u_demUvScale;       // core.zw / full.zw
uniform vec2 u_demUvOffset;      // (core.xy - full.xy) / full.zw
uniform vec2 u_shadeStep;        // u_invDemTexSize * u_shadeRadius

varying vec2 v_demUV;
varying vec2 v_tapL;
varying vec2 v_tapR;
varying vec2 v_tapD;
varying vec2 v_tapU;

void main() {
    vec4 pos = vec4(position, 0.0, 1.0);
    pos.xy += u_translate;

    gl_Position = u_projection * pos;

    vec2 uv = a_uv * u_demUvScale + u_demUvOffset;
    v_demUV = uv;
    v_tapL  = uv - vec2(u_shadeStep.x, 0.0);
    v_tapR  = uv + vec2(u_shadeStep.x, 0.0);
    v_tapD  = uv - vec2(0.0, u_shadeStep.y);
    v_tapU  = uv + vec2(0.0, u_shadeStep.y);
}

)glsl";

#endif // _MapDraw_shaders_terrain_vertex_hpp_
