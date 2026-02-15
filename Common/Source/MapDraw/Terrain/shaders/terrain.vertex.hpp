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

varying vec2 v_uv;         // Passed to fragment shader for stable interpolation

void main() {
    // 1. Construct vertex position in local tile space
    vec4 pos = vec4(position, 0.0, 1.0);

    // 2. Apply translation for this tile (typically derived from world position)
    pos.xy += u_translate;

    // 3. Apply projection transform (to clip-space)
    gl_Position = u_projection * pos;

    // 4. Pass tile-local UV directly to fragment shader

    // These UVs remain in [0,1] range and interpolate perfectly across the quad,
    // avoiding precision drift at tile boundaries.
    v_uv = a_uv;
}

)glsl";

#endif // _MapDraw_shaders_terrain_vertex_hpp_
