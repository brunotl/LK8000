/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   DemTile.h
 */
#ifndef MapDraw_Terrain_DemTile_h
#define MapDraw_Terrain_DemTile_h

#include <memory>
#include <tuple>
#include <glm/glm.hpp>

#include "Screen/OpenGL/Texture.hpp"

// Tile management
// created in loader thread, used in main thread, no need threading sync
struct DemTile {
  unsigned lod = 0;       // LOD level (zoom multiplier)
  int row = -1;           // Tile row index
  int col = -1;           // Tile column index

  unsigned width = 0;     // Texture width in pixels
  unsigned height = 0;    // Texture height in pixels

  int16_t min_height = 0;  // Min elevation in tile
  int16_t max_height = 0;  // Max elevation in tile

  // Geographic bounds (minLon, minLat, lonSpan, latSpan)
  glm::vec4 bounds{0, 0, 0, 0};
  glm::vec4 core_bounds{0, 0, 0, 0};  // Core without overlap

  void SetTextureData(std::unique_ptr<uint8_t[]>&& data) {
    texture = nullptr;
    texture_data = std::move(data);
  }

  GLTexture* GetTexture() {
    if (!texture && texture_data) {
      // Create OpenGL texture, must be done in main thread...
      texture = std::make_unique<GLTexture>(GL_RGBA, width, height, GL_RGBA,
                                            GL_UNSIGNED_BYTE, texture_data.get());
      texture->EnableInterpolation();
      texture_data = nullptr;
    }
    return texture.get();
  }

private:
  std::unique_ptr<GLTexture> texture;
  std::unique_ptr<uint8_t[]> texture_data;
};

using TileKey = std::tuple<unsigned, int, int>;  // {lod, row, col}

struct TileKeyHash {
  std::size_t operator()(const TileKey& k) const noexcept {
    const auto h1 = std::hash<unsigned>{}(std::get<0>(k));
    const auto h2 = std::hash<int>{}(std::get<1>(k));
    const auto h3 = std::hash<int>{}(std::get<2>(k));
    return h1 ^ (h2 << 1) ^ (h3 << 2);
  }
};

#endif /* MapDraw_Terrain_DemTile_h */
