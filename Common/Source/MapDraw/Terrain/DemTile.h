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
#include "Event/Globals.hpp"
#include "Event/Queue.hpp"

// Helper function to delete OpenGL texture using event
static inline void DeleteTexture(void* texture) {
  delete static_cast<GLTexture*>(texture);
}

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

  glm::vec2 metersPerTexel{0, 0};  // Meters per texel in X and Y directions

  glm::vec2 uvScale{0, 0};   // UV scale for core region within the full tile
  glm::vec2 uvOffset{0, 0};  // UV offset for core region within the full tile

  void SetTextureData(std::unique_ptr<uint8_t[]>&& data) {
    texture = nullptr;
    texture_data = std::move(data);
  }

  GLTexture* GetTexture() {
    if (!texture && texture_data) {
      // Create OpenGL texture, must be done in main thread...
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      texture = std::make_unique<GLTexture>(
          GL_RGB, width, height, GL_RGB, GL_UNSIGNED_BYTE, texture_data.get());
      texture->EnableInterpolation();
      texture_data = nullptr;
    }
    return texture.get();
  }

  ~DemTile() {
    if (texture) {

      GLTexture* tmp = texture.release();

      // Ensure texture is deleted in main thread
      event_queue->Push(DeleteTexture, tmp);
    }
  }

private:
  std::unique_ptr<GLTexture> texture;
  std::unique_ptr<uint8_t[]> texture_data;
};

using TileKey = std::tuple<unsigned, int, int>;  // {lod, row, col}

struct TileKeyHash {
  // 64-bit finalizer (the output step of SplitMix64).
  // Structure: MurmurHash3's fmix64, by Austin Appleby.
  // Shifts and multipliers: David Stafford's "Mix13".
  //    http://zimbry.blogspot.com/2011/09/better-bit-mixing-improving-on.html
  // Reference implementation (Sebastiano Vigna, public domain):
  //    https://prng.di.unimi.it/splitmix64.c
  // Bijective on 64-bit values. Not cryptographic.
  static constexpr std::uint64_t mix(std::uint64_t x) noexcept {
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
  }

  std::size_t operator()(const TileKey& k) const noexcept {
    const auto [lod, row, col] = k;
    // Pack row (high 32 bits) and col (low 32 bits); assumes int <= 32 bits.
    const auto rc = (std::uint64_t{static_cast<std::uint32_t>(row)} << 32) |
                    static_cast<std::uint32_t>(col);
    // Mix before adding lod so that neighbouring tiles and LODs don't cancel.
    return static_cast<std::size_t>(mix(mix(rc) + lod));
  }
};

#endif /* MapDraw_Terrain_DemTile_h */
