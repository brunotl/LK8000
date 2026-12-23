/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/
#pragma once

#include "externs.h"
#include "TerrainRenderer.h"
#include "Draw/ScreenProjection.h"
#include "Terrain/STHeightBuffer.h"
#include "ColorRamps.h"
#include <Screen/OpenGL/Buffer.hpp>
#include <Screen/OpenGL/Texture.hpp>
#include "Util/Cache.hpp"
#include <tuple>
#include <array>
#include <atomic>
#include "AsyncLoader.h"
#include "DemTile.h"

#include "Screen/OpenGL/Uniform.h"

class LKSurface;
class RasterMap;
struct TERRAIN_INFO;

/**
 * @brief Hardware-accelerated terrain renderer using OpenGL ES 2.0 shaders.
 *
 * Implements efficient tile-based rendering with:
 * - Dynamic LOD selection based on zoom level
 * - Tile caching to minimize texture uploads
 * - Pre-computed normals in DEM texture
 * - Color ramp lookup texture for fast shading
 */
class TerrainRendererGLES : public TerrainRenderer {
 public:
  TerrainRendererGLES();
  ~TerrainRendererGLES() override = default;

  // Delete copy/move operations for safety
  TerrainRendererGLES(const TerrainRendererGLES&) = delete;
  TerrainRendererGLES& operator=(const TerrainRendererGLES&) = delete;
  TerrainRendererGLES(TerrainRendererGLES&&) = delete;
  TerrainRendererGLES& operator=(TerrainRendererGLES&&) = delete;

  void Draw(LKSurface& Surface, const PixelRect& screenRect,
            const ScreenProjection& proj, double sunazimuth, double sunelevation) override;

 private:

 // Internal state update methods
  void UpdateMinAltitude(int16_t Altitude);
  void UpdateColorRampTexture();

  // Color ramp generation
  std::vector<RGB8Color> BuildColorRampData();

  // Shader initialization
  void InitShaders();

  // Visibility and LOD calculation
  struct VisibleRegion {
    double left, right, top, bottom;  // Geographic bounds
    int col0, col1, row0, row1;       // DEM grid indices
    unsigned lodZoom;                 // LOD multiplier
  };

  VisibleRegion CalculateVisibleRegion(const PixelRect& screenRect,
                                       const ScreenProjection& proj,
                                       const TERRAIN_INFO& info) const;

  std::shared_ptr<DemTile> GetTile(unsigned lod, int tileRow, int tileCol, uint32_t priority);

  static
  std::shared_ptr<DemTile> CreateTile(unsigned lod, int tileRow, int tileCol);

  void CacheTile(const TileKey& key);

  // Tile rendering
  struct TileQuad {
    std::array<FloatPoint, 4> vertices;  // Screen positions
    glm::vec4 coreBounds;                // Geographic core bounds
  };

  bool ComputeTileQuad(const DemTile& tile, const ScreenProjection& proj,
                       const PixelRect& screenRect, TileQuad& outQuad) const;

  void RenderTile(DemTile& tile, const TileQuad& quad, const FloatPoint& metersPerPixel);

  void RenderOutsideTileRange(const PixelRect& screenRect,
                              const VisibleRegion& visible,
                              const ScreenProjection& proj,
                              const TERRAIN_INFO& info);

  void RenderMissingTile(unsigned lod, int tileRow, int tileCol,
                         const PixelRect& screenRect,
                         const ScreenProjection& proj,
                         const TERRAIN_INFO& info);

  struct TileCoreRegion {
    int colCore0 = 0;
    int rowCore0 = 0;
    int coreW = 0;
    int coreH = 0;
    glm::vec4 coreBounds{0, 0, 0, 0};  // minLon, minLat, lonSpan, latSpan
  };
  static bool ComputeTileCoreRegion(const TERRAIN_INFO& info, unsigned lod,
                                    int tileRow, int tileCol,
                                    TileCoreRegion& out);

  // OpenGL resources
  OpenGL::program_unique_ptr m_program;
  std::unique_ptr<GLArrayBuffer> m_vbo;
  std::unique_ptr<GLTexture> m_colorRampTexture;

  // Shader uniforms
  struct Uniforms {
    GLProgram &program;  // doit rester le premier membre

    explicit Uniforms(GLProgram &p) : program(p) {}

    Uniform<glm::mat4> projection{program, "u_projection"};
    Uniform<glm::vec2> translate{program, "u_translate"};
    Uniform<TextureUnit> demSampler{program, "u_demSampler"};
    Uniform<TextureUnit> colorRampSampler{program, "u_colorRampSampler"};
    Uniform<glm::vec2> demTexSize{program, "u_demTexSize"};
    Uniform<glm::vec2> invDemTexSize{program, "u_invDemTexSize"};
    Uniform<glm::vec3> sunVector{program, "u_sunVector"};
    Uniform<bool> doShading{program, "u_doShading"};
    Uniform<float> tileHeightMin{program, "u_tileHeightMin"};
    Uniform<float> tileHeightSpan{program, "u_tileHeightSpan"};
    Uniform<float> globalHeightMin{program, "u_globalHeightMin"};
    Uniform<float> invGlobalHeightRange{program, "u_invGlobalHeightRange"};
    Uniform<bool> showIsolines{program, "u_showIsolines"};
    Uniform<float> contourInterval{program, "u_contourInterval"};
    Uniform<float> invContourInterval{program, "u_invContourInterval"};
    Uniform<float> autoContrast{program, "u_autoContrast"};
    Uniform<glm::vec2> slopeScale{program, "u_slopeScale"};
    Uniform<float> texelsPerPixel{program, "u_texelsPerPixel"};
    Uniform<float> contourFade{program, "u_contourFade"};
    Uniform<glm::vec2> shadeStep{program, "u_shadeStep"};
    Uniform<float> invShadeRadius{program, "u_invShadeRadius"};
    Uniform<glm::vec2> demUvScale{program, "u_demUvScale"};
    Uniform<glm::vec2> demUvOffset{program, "u_demUvOffset"};
  };

  std::optional<Uniforms> m_uniforms;

  std::optional<int16_t> m_globalMinHeight;

  // State tracking for updates
  const TerrainColorRamp* m_lastColorRamp = nullptr;
  double m_last_terrain_whiteness = 0.0;
  short m_last_auto_contrast = 0;

  Mutex m_cacheMutex;

  // Tile cache
  static constexpr size_t TILE_CACHE_CAPACITY = 64;
  using TileCache = Cache<TileKey, std::shared_ptr<DemTile>,
                          TILE_CACHE_CAPACITY, TileKeyHash>;
  TileCache m_tileCache;

  using TileAsyncLoader = AsyncLoader<TileKey, TileKeyHash>;
  // limit the number of concurrent tile loads to the cache capacity
  TileAsyncLoader m_tileLoader{ [this](const TileKey& key) {
        CacheTile(key);
      }, TILE_CACHE_CAPACITY};
  
  // Cache invalidation tracking
  std::weak_ptr<RasterMap> m_cachedMap;
  std::atomic<uint64_t> m_tileMapGeneration{0};

  // Tile configuration
  static constexpr unsigned TILE_SIZE = 254;  // Base tile size (base + 2*overlap = 256, power of 2)
  static constexpr int TILE_OVERLAP = 4;      // Applied on each edge for seamless sampling

  // Color ramp texture dimensions
  static constexpr int COLOR_RAMP_WIDTH = 256;   // Height values
  static constexpr int COLOR_RAMP_HEIGHT = 128;  // Illumination (-64 to +63)
};
