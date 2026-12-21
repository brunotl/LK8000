/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

#include "TerrainRendererGles.h"
#include "RasterTerrain.h"
#include "ColorRamps.h"
#include "Asset.hpp"
#include "NavFunctions.h"
#include "Util/Clamp.hpp"

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <array>

#define GLM_FORCE_CTOR_INIT
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "Screen/OpenGL/Shaders.hpp"
#include "Screen/OpenGL/Texture.hpp"
#include "Screen/OpenGL/Buffer.hpp"
#include "Screen/OpenGL/Globals.hpp"
#include "Screen/OpenGL/Uniform.h"
#include "Screen/OpenGL/VertexPointer.hpp"

#include "shaders/terrain.fragment.hpp"
#include "shaders/terrain.vertex.hpp"

#include "spiral_iterate.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdint>

namespace {

// Constants for geographic calculations
constexpr double METERS_PER_DEG_LAT = 111320.0;

// Axis-aligned bounding box
struct AABB {
  float left, right, top, bottom;

  bool Intersects(const PixelRect& rect) const {
    return !(right < rect.left || left > rect.right || bottom < rect.top ||
             top > rect.bottom);
  }
};

AABB ComputeAABB(const std::array<FloatPoint, 4>& points) {
  AABB result{std::min({points[0].x, points[1].x, points[2].x, points[3].x}),
              std::max({points[0].x, points[1].x, points[2].x, points[3].x}),
              std::min({points[0].y, points[1].y, points[2].y, points[3].y}),
              std::max({points[0].y, points[1].y, points[2].y, points[3].y})};
  return result;
}

void RenderSolidConvexPolygon(
    const std::span<const FloatPoint>& vertices) {
  if (vertices.size() < 3) {
    return;
  }

  OpenGL::solid_shader->Use();
  glUniformMatrix4fv(OpenGL::solid_modelview, 1, GL_FALSE,
                     glm::value_ptr(glm::mat4(1)));
  MapWindow::hInvBackgroundBrush[BgMapColor]->Bind();

  const ScopeVertexPointer vp(vertices.data());
  glDrawArrays(GL_TRIANGLE_FAN, 0, vertices.size());
}

void RenderSolidRect(float l, float t, float r, float b) {
  RenderSolidConvexPolygon(
      std::to_array<FloatPoint>({{l, t}, {l, b}, {r, b}, {r, t}}));
}

using Polygon = std::vector<FloatPoint>;
using PolygonView = std::span<const FloatPoint>;

template <typename DistFn>
Polygon clipHalfPlane(const Polygon& poly, DistFn d) {
  Polygon out;
  const size_t n = poly.size();
  if (n == 0) {
    return out;
  }
  out.reserve(n + 2);

  for (size_t i = 0; i < n; ++i) {
    const FloatPoint& cur = poly[i];
    const FloatPoint& nxt = poly[(i + 1) % n];
    const float dc = d(cur);
    const float dn = d(nxt);
    const bool curIn = dc >= 0.f;
    const bool nxtIn = dn >= 0.f;

    if (curIn) {
      out.push_back(cur);
    }
    if (curIn != nxtIn) {
      const float t = dc / (dc - dn);
      out.push_back(cur + (nxt - cur) * t);
    }
  }
  return out;
}

float signedArea(PolygonView p) {  // x2
  float a = 0.f;
  for (size_t i = 0; i < p.size(); ++i) {
    const auto& u = p[i];
    const auto& v = p[(i + 1) % p.size()];
    a += CrossProduct(u, v);
  }
  return a;
}

void RenderSolidSubtractConvex(PolygonView screen, PolygonView grid) {
  constexpr float kMinArea2 = 1e-3f;  // aire x2 minimale (px²)

  // Grid orientation (independent of Y-up / Y-down screen convention).
  const float orient = signedArea(grid) >= 0.f ? 1.f : -1.f;

  Polygon remaining(screen.begin(), screen.end());
  const size_t n = grid.size();

  for (size_t i = 0; i < n && !remaining.empty(); ++i) {
    const FloatPoint a = grid[i];
    const FloatPoint b = grid[(i + 1) % n];

    // > 0 means the point is on the interior side of the current edge.
    auto inside = [&](const FloatPoint& p) {
      return orient * CrossProduct(b - a, p - a);
    };
    auto outside = [&](const FloatPoint& p) {
      return -inside(p);
    };

    Polygon piece = clipHalfPlane(remaining, outside);
    if (piece.size() >= 3 && std::fabs(signedArea(piece)) > kMinArea2) {
      RenderSolidConvexPolygon(piece);
    }

    remaining = clipHalfPlane(remaining, inside);
  }
}

// iso-lines settings
bool DrawIsoLines() {
  if (!IsoLine_Config) {
    return false;
  }
  const double current_scale = Units::FromDistance(MapWindow::zoom.Scale());
  if (current_scale >= 7500 || current_scale <= 100) {
      // No Iso line if zoom are too small or too huge [7.5km - 100m]
      return false;
  }
  return true;
};

float ContourInterval(float metersPerPixel) {
  // Target: ~5-10 pixels between contour lines for readability
  // TODO : maybe it need to repends of screen density (dpi)
  float targetSpacing = 10.0f;  // pixels
  float heightPerScreen = metersPerPixel * targetSpacing;

  // Round to "nice" intervals: 10, 20, 50, 100, 200, 500, 1000, etc.
  auto intervals = std::to_array<float>(
      {50, 100, 200, 500, 1000, 2000, 5000, 10000});

  float bestInterval = intervals.back();
  for (auto interval : intervals) {
    if (interval >= heightPerScreen) {
      bestInterval = interval;
      break;
    }
    bestInterval = interval;
  }

  return bestInterval;
}

/**
 * Helper to use raw buffer as 2D array
 */
template <typename T>
class rows_span final {
 public:
  rows_span() = delete;
  rows_span(const rows_span&) = delete;
  rows_span& operator=(const rows_span&) = delete;
  rows_span(rows_span&&) = delete;
  rows_span& operator=(rows_span&&) = delete;

  rows_span(T* data, size_t width)
      : m_data(data), m_width(width) {}

  T* operator[](size_t row) {
    return m_data + row * m_width;
  }

 private:
  T* m_data;
  size_t m_width;
};

template <typename T>
class ScopeBind final {
 public:
  ScopeBind(T& object) : m_object(object) {
    m_object.Bind();
  }

  ~ScopeBind() {
    m_object.Unbind();
  }

 private:
  T& m_object;
};

template <typename T>
ScopeBind(T&) -> ScopeBind<T>;

}  // namespace

TerrainRendererGLES::TerrainRendererGLES() {
  auto loader_callback = [&](const auto& key) {
    CacheTile(key);
  };

  m_tileLoader =
      std::make_unique<TileAsyncLoader>(loader_callback, TILE_CACHE_CAPACITY);

  InitShaders();
}

void TerrainRendererGLES::InitShaders() {
  m_program =
      OpenGL::CompileProgram(terrain_vertex_shader, terrain_fragment_shader);

  m_program->BindAttribLocation(OpenGL::Attribute::POSITION, "position");
  m_program->BindAttribLocation(OpenGL::Attribute::TEXCOORD, "a_uv");

  OpenGL::LinkProgram(*m_program);
  m_uniforms.emplace(*m_program);
}

void TerrainRendererGLES::UpdateMinAltitude(int16_t Altitude) {

  if (TerrainColorRamps::at(TerrainRamp).useMinAlt) {
    if (m_globalMinHeight.has_value()) {
      m_globalMinHeight = std::min(m_globalMinHeight.value(), Altitude);
    }
    else {
      m_globalMinHeight = Altitude;
    }
  }
  else {
    m_globalMinHeight.reset();
  }

  // GA Relative mode adjustment
  if (TerrainRamp == 13 && !GPS_INFO.NAVWarning) {
    m_globalMinHeight = static_cast<int16_t>(
        CALCULATED_INFO.Flying ? GPS_INFO.Altitude - 150  // 500ft below
                               : GPS_INFO.Altitude + 100  // 330ft above
    );
  }
}

std::vector<RGB8Color> TerrainRendererGLES::BuildColorRampData() {
  std::vector<RGB8Color> texData(COLOR_RAMP_WIDTH * COLOR_RAMP_HEIGHT);

  auto& terrain_ramp = TerrainColorRamps::at(TerrainRamp);
  const height_color_t& tshadow = terrain_ramp.shadow;
  const height_color_t& thighlight = terrain_ramp.highlight;

  constexpr int halfHeight = COLOR_RAMP_HEIGHT / 2;

  double min_height = terrain_ramp.colors.front().height;
  double max_height = terrain_ramp.colors.back().height;
  double scale = (max_height - min_height) / 256.0;

  short auto_contrast = GetContrast();

  for (int h = 0; h < COLOR_RAMP_WIDTH; ++h) {
    const RGB8Color base = ColorRampLookup(h * scale + min_height, terrain_ramp);

    for (int y = 0; y < COLOR_RAMP_HEIGHT; ++y) {
      const int mag = y - halfHeight;
      RGB8Color final =
          TerrainShading(tshadow, thighlight, mag * auto_contrast / 128, base);
      final = terrain_lightness(final, TerrainWhiteness);

      texData[y * COLOR_RAMP_WIDTH + h] = final;
    }
  }

  return texData;
}

void TerrainRendererGLES::UpdateColorRampTexture() {
  auto* colorRamp = &TerrainColorRamps::at(TerrainRamp);

  short auto_contrast = GetContrast();

  if (m_colorRampTexture) {

    // Check if update needed
    if (colorRamp == m_lastColorRamp &&
        m_last_terrain_whiteness == TerrainWhiteness &&
        m_last_auto_contrast == auto_contrast) {
      return;
    }
  }
  m_globalMinHeight.reset();
  m_lastColorRamp = colorRamp;
  m_last_terrain_whiteness = TerrainWhiteness;
  m_last_auto_contrast = auto_contrast;

  std::vector<RGB8Color> texData = BuildColorRampData();

  m_program->Use();

  glActiveTexture(GL_TEXTURE1);
  m_colorRampTexture =
      std::make_unique<GLTexture>(GL_RGB, COLOR_RAMP_WIDTH, COLOR_RAMP_HEIGHT,
                                  GL_RGB, GL_UNSIGNED_BYTE, texData.data());
  m_colorRampTexture->EnableInterpolation();

  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
}

TerrainRendererGLES::VisibleRegion TerrainRendererGLES::CalculateVisibleRegion(
    const PixelRect& screenRect, const ScreenProjection& proj,
    const TERRAIN_INFO& info) const {
  VisibleRegion region{};

  // Project screen corners to geographic coordinates
  const GeoPoint gTL = proj.ToGeoPoint(screenRect.GetTopLeft());
  const GeoPoint gTR = proj.ToGeoPoint(screenRect.GetTopRight());
  const GeoPoint gBL = proj.ToGeoPoint(screenRect.GetBottomLeft());
  const GeoPoint gBR = proj.ToGeoPoint(screenRect.GetBottomRight());

  // Compute geographic bounds
  region.left =
      std::min({gTL.longitude, gTR.longitude, gBL.longitude, gBR.longitude});
  region.right =
      std::max({gTL.longitude, gTR.longitude, gBL.longitude, gBR.longitude});
  region.top =
      std::max({gTL.latitude, gTR.latitude, gBL.latitude, gBR.latitude});
  region.bottom =
      std::min({gTL.latitude, gTR.latitude, gBL.latitude, gBR.latitude});

  // Convert to DEM grid indices
  const auto lonToCol = [&](double lon) -> int {
    const double rel = (lon - info.Left) / (info.Right - info.Left);
    return std::clamp<int>(rel * info.Columns, 0, info.Columns - 1);
  };

  const auto latToRow = [&](double lat) -> int {
    const double rel = (info.Top - lat) / (info.Top - info.Bottom);
    return std::clamp<int>(rel * info.Rows, 0, info.Rows - 1);
  };

  region.col0 = lonToCol(region.left);
  region.col1 = lonToCol(region.right);
  region.row0 = latToRow(region.top);
  region.row1 = latToRow(region.bottom);

  // Calculate LOD based on screen resolution vs DEM resolution
  const GeoPoint& centerGeo = proj.GetGeoOrigin();
  const double metersPerPixel = proj.GetMetersPerPixel().x;

  const double metersPerDegLon =
      centerGeo.Distance({centerGeo.latitude, centerGeo.longitude + 1.0});

  const double demMetersPerTexel = info.StepSize * metersPerDegLon;

  const double texelsPerPixel = demMetersPerTexel / metersPerPixel;
  region.lodZoom = std::max<unsigned>(1u, std::ceil(1.0 / texelsPerPixel));

  return region;
}

bool TerrainRendererGLES::ComputeTileQuad(const DemTile& tile,
                                          const ScreenProjection& proj,
                                          const PixelRect& screenRect,
                                          TileQuad& outQuad) const {
  // Extract core geographic bounds
  const double lon0 = tile.core_bounds.x;
  const double lat0 = tile.core_bounds.y;
  const double lon1 = lon0 + tile.core_bounds.z;
  const double lat1 = lat0 + tile.core_bounds.w;

  const GeoToScreen<FloatPoint> ToScreen(proj);

  // Project to screen coordinates
  outQuad.vertices = {
      ToScreen({lat1, lon0}),  // TL
      ToScreen({lat0, lon0}),  // BL
      ToScreen({lat1, lon1}),  // TR
      ToScreen({lat0, lon1})   // BR
  };
  outQuad.coreBounds = tile.core_bounds;

  // Cull using AABB
  const AABB aabb = ComputeAABB(outQuad.vertices);
  return aabb.Intersects(screenRect);
}

void TerrainRendererGLES::RenderOutsideTileRange(const PixelRect& screenRect,
                                                 const VisibleRegion& visible,
                                                 const ScreenProjection& proj,
                                                 const TERRAIN_INFO& info) {
  const int columns = static_cast<int>(info.Columns);
  const int rows = static_cast<int>(info.Rows);
  if (columns <= 0 || rows <= 0) {
    return;
  }

  const int zoomStep = std::max<int>(1, visible.lodZoom);
  const int effectiveTileSize = TILE_SIZE * zoomStep;

  const int col0 = visible.col0;
  const int col1 = std::min(columns - 1, visible.col1);
  const int row0 = visible.row0;
  const int row1 = std::min(rows - 1, visible.row1);

  const int gridCol0 = col0 / effectiveTileSize;
  const int gridCol1 = col1 / effectiveTileSize;
  const int gridRow0 = row0 / effectiveTileSize;
  const int gridRow1 = row1 / effectiveTileSize;

  const auto lonAt = [&](int col) {
    const double lonScale = (info.Right - info.Left) / columns;
    return info.Left + col * lonScale;
  };
  const auto latAt = [&](int row) {
    const double latScale = (info.Top - info.Bottom) / rows;
    return info.Top - row * latScale;
  };

  const double lon0 = lonAt(gridCol0 * effectiveTileSize);
  const double lon1 = lonAt(std::min((gridCol1 + 1) * effectiveTileSize, columns));
  const double lat1 = latAt(gridRow0 * effectiveTileSize);
  const double lat0 = latAt(std::min((gridRow1 + 1) * effectiveTileSize, rows));

  const GeoToScreen<FloatPoint> ToScreen(proj);

  const auto grid = std::to_array<FloatPoint>({
      ToScreen({lat1, lon0}),  // TL
      ToScreen({lat1, lon1}),  // TR
      ToScreen({lat0, lon1}),  // BR
      ToScreen({lat0, lon0}),  // BL
  });

  const auto screen = std::to_array<FloatPoint>({
      {screenRect.left, screenRect.top},
      {screenRect.right, screenRect.top},
      {screenRect.right, screenRect.bottom},
      {screenRect.left, screenRect.bottom},
  });

  RenderSolidSubtractConvex(screen, grid);
}

bool TerrainRendererGLES::ComputeTileCoreRegion(const TERRAIN_INFO& info,
                                                unsigned lod, int tileRow,
                                                int tileCol,
                                                TileCoreRegion& out) {
  const int columns = static_cast<int>(info.Columns);
  const int rows = static_cast<int>(info.Rows);
  if (columns <= 0 || rows <= 0) {
    return false;
  }

  const int zoomStep = std::max<int>(1, lod);
  const int effectiveTileSize = TILE_SIZE * zoomStep;
  out.colCore0 = tileCol * effectiveTileSize;
  out.rowCore0 = tileRow * effectiveTileSize;
  out.coreW = std::min(columns - out.colCore0, effectiveTileSize);
  out.coreH = std::min(rows - out.rowCore0, effectiveTileSize);
  if (out.coreW <= 0 || out.coreH <= 0) {
    return false;
  }

  const double lonScale = (info.Right - info.Left) / columns;
  const double latScale = (info.Top - info.Bottom) / rows;
  const auto lonAt = [&](int col) {
    return info.Left + col * lonScale;
  };
  const auto latAt = [&](int row) {
    return info.Top - row * latScale;
  };

  const double coreLon0 = lonAt(out.colCore0);
  const double coreLon1 = lonAt(out.colCore0 + out.coreW);
  const double coreLat1 = latAt(out.rowCore0);
  const double coreLat0 = latAt(out.rowCore0 + out.coreH);

  out.coreBounds = {
    coreLon0,
    coreLat0,
    coreLon1 - coreLon0,
    coreLat1 - coreLat0
  };
  return true;
}

void TerrainRendererGLES::RenderMissingTile(
    unsigned lod, int tileRow, int tileCol, const PixelRect& screenRect,
    const ScreenProjection& proj, const TERRAIN_INFO& info) {
  TileCoreRegion core;
  if (!ComputeTileCoreRegion(info, lod, tileRow, tileCol, core)) {
    return;
  }
  const double lon0 = core.coreBounds.x;
  const double lat0 = core.coreBounds.y;
  const double lon1 = lon0 + core.coreBounds.z;
  const double lat1 = lat0 + core.coreBounds.w;

  const GeoToScreen<FloatPoint> ToScreen(proj);
  const auto vertices = std::to_array<FloatPoint>({
      ToScreen({lat1, lon0}),  // TL
      ToScreen({lat1, lon1}),  // TR
      ToScreen({lat0, lon1}),  // BR
      ToScreen({lat0, lon0}),  // BL
  });
  if (ComputeAABB(vertices).Intersects(screenRect)) {
    RenderSolidConvexPolygon(vertices);
  }
}

void TerrainRendererGLES::RenderTile(DemTile& tile, const TileQuad& quad, const FloatPoint& metersPerPixel) {
  // Bind DEM texture
  glActiveTexture(GL_TEXTURE0);
  auto texture = tile.GetTexture();
  if (!texture) {
    return;
  }
  ScopeBind texture_bind(*texture);

  Uniforms &u = *m_uniforms;

  u.demSampler.Set(TextureUnit{0});

  // Set tile-specific uniforms
  u.tileHeightMin.Set(static_cast<float>(tile.min_height));
  u.tileHeightSpan.Set(static_cast<float>(tile.max_height - tile.min_height));

  u.demTexSize.Set({static_cast<float>(tile.width), static_cast<float>(tile.height)});
  u.invDemTexSize.Set({1.0f / tile.width, 1.0f / tile.height});

  u.slopeScale.Set({1.25 / tile.metersPerTexel.x, 1.25 / tile.metersPerTexel.y});

  u.demUvScale.Set({tile.uvScale.x, tile.uvScale.y});
  u.demUvOffset.Set({tile.uvOffset.x, tile.uvOffset.y});

  const float texelsPerPixel =
      std::clamp(std::max(metersPerPixel.x / tile.metersPerTexel.x,
                          metersPerPixel.y / tile.metersPerTexel.y),
                 1.0f / 64.0f, 64.0f);
  u.texelsPerPixel.Set(texelsPerPixel);

  const float R =
      std::clamp(std::max(2.0f, texelsPerPixel), 1.0f, TILE_OVERLAP - 1.0f);
  const float fade = 1.0f - glm::smoothstep(1.0f, 3.0f, texelsPerPixel);

  u.contourFade.Set(fade);

  u.shadeStep.Set(glm::vec2{R / static_cast<float>(tile.width), R / static_cast<float>(tile.height)});       // texW/texH = DEM texture size
  u.invShadeRadius.Set(0.5f / R);

  // Build vertex data: position (x,y) + UV (u,v)
  const auto vertices = std::to_array<GLfloat>({
      quad.vertices[0].x, quad.vertices[0].y, 0.0f, 0.0f,  // TL
      quad.vertices[1].x, quad.vertices[1].y, 0.0f, 1.0f,  // BL
      quad.vertices[2].x, quad.vertices[2].y, 1.0f, 0.0f,  // TR
      quad.vertices[3].x, quad.vertices[3].y, 1.0f, 1.0f,  // BR
  });

  if (!m_vbo) {
    m_vbo = std::make_unique<GLArrayBuffer>();
  }
  m_vbo->Load(vertices);
  ScopeBind vbo_bind(*m_vbo);

  constexpr GLsizei stride = 4 * sizeof(GLfloat);
  constexpr GLsizei texCoordOffset = 2 * sizeof(GLfloat);

  ScopeVertexPointer scopeVertexPointer;
   // position attribute (x, y)
  scopeVertexPointer.Update(GL_FLOAT, stride, nullptr);

  ScopeVertexPointer<OpenGL::Attribute::TEXCOORD> scopeVertexTexPointer;
  // texture coordinate attribute (u, v)
  scopeVertexTexPointer.Update(GL_FLOAT, stride,
                               reinterpret_cast<void*>(texCoordOffset));

  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void TerrainRendererGLES::Draw(LKSurface&, const PixelRect& screenRect,
                               const ScreenProjection& proj, double sunazimuth, double sunelevation) {
  // Signal a new frame to the tile loader for priority handling.
  m_tileLoader->next_frame();

  if (!m_program) {
    RenderSolidRect(screenRect.left, screenRect.top, screenRect.right, screenRect.bottom);
    return;
  }

  auto displayMap = RasterTerrain::TerrainMap.get();

  const int16_t* demData = displayMap ? displayMap->GetTerrainMem() : nullptr;
  if (!demData) {
    RenderSolidRect(screenRect.left, screenRect.top, screenRect.right, screenRect.bottom);
    return;
  }

  // Invalidate cache if map changed
  if (m_cachedMap.lock() != displayMap) {
    WithLock(m_cacheMutex, [&] {
      m_cachedMap = displayMap;
      ++m_tileMapGeneration;
      m_tileCache.Clear();
    });
    m_tileLoader->Clear();
  }

  CalculateAutoContrast(MapWindow::zoom.RealScale());

  const TERRAIN_INFO& info = displayMap->GetTerrainInfo();
  // Calculate visible region and LOD
  VisibleRegion visible = CalculateVisibleRegion(screenRect, proj, info);

  // Update rendering state
  UpdateColorRampTexture();

  // Bind shader program
  m_program->Use();
  Uniforms &u = *m_uniforms;

  // Set global uniforms
  u.projection.Set(OpenGL::projection_matrix);
  u.translate.Set(glm::vec2{OpenGL::translate.x, OpenGL::translate.y});

  // Iso-lines settings
  u.showIsolines.Set(DrawIsoLines());
  const FloatPoint& metersPerPixel = proj.GetMetersPerPixel();
  const float contourInterval = ContourInterval(Length(metersPerPixel));
  u.contourInterval.Set(contourInterval);
  u.invContourInterval.Set(1.0f / contourInterval);

  // Pass contrast to shader (whiteness handled in Color Ramp)
  u.autoContrast.Set(static_cast<float>(GetContrast()) / 128.0f);

  // Shading settings
  bool doShading = DoShading();
  u.doShading.Set(doShading);
  if (doShading) {
    // calculate sunlight vector
    const double fudgeelevation =
        glm::radians(10.0 + 80.0 * GetBrightness() / 255.0);
    const double rad_azimuth = glm::radians(sunazimuth);
    glm::vec3 sunVector = {
      glm::sin(rad_azimuth) * glm::cos(fudgeelevation),
      glm::cos(rad_azimuth) * glm::cos(fudgeelevation),
      glm::sin(fudgeelevation)
    };
    sunVector = glm::normalize(sunVector);

    // Transform sun vector to map space
    const glm::mat4 mapMatrix = proj.ToGLM();
    sunVector =
        glm::normalize(glm::vec3(mapMatrix * glm::vec4(sunVector, 0.0f)));
    u.sunVector.Set(sunVector);
  }

  // Bind color ramp texture
  glActiveTexture(GL_TEXTURE1);
  if (m_colorRampTexture) {
    m_colorRampTexture->Bind();
  }
  u.colorRampSampler.Set(TextureUnit{1});
  glActiveTexture(GL_TEXTURE0);

  AtScopeExit(&) {
    // Cleanup OpenGL state at exit
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    GLArrayBuffer::Unbind();
    glUseProgram(0);

    SetDirty(false);
  };

  auto& terrain_ramp = TerrainColorRamps::at(TerrainRamp);

  GLfloat min_height = terrain_ramp.colors.front().height + m_globalMinHeight.value_or(0);
  GLfloat max_height = terrain_ramp.colors.back().height + m_globalMinHeight.value_or(0);

  // Set the reciprocal global height range used by the shader.
  const GLfloat heightRange = max_height - min_height;
  u.globalHeightMin.Set(min_height);
  u.invGlobalHeightRange.Set(
      std::abs(heightRange) > 1.0e-6f ? 1.0f / heightRange : 0.0f);

  const unsigned effectiveTileSize = TILE_SIZE * visible.lodZoom;
  const int tileCol0 = visible.col0 / effectiveTileSize;
  const int tileCol1 = visible.col1 / effectiveTileSize;
  const int tileRow0 = visible.row0 / effectiveTileSize;
  const int tileRow1 = visible.row1 / effectiveTileSize;

  RenderOutsideTileRange(screenRect, visible, proj, info);
  m_program->Use();

  size_t visible_count = 0;
  spiral_iterate((tileCol1 - tileCol0) + 1, (tileRow1 - tileRow0) + 1,
      [&](size_t x, size_t y, size_t idx) {
        const int tc = tileCol0 + x;
        const int tr = tileRow0 + y;

        if (tc >= tileCol0 && tc <= tileCol1 && tr >= tileRow0 && tr <= tileRow1) {
          auto tile = GetTile(visible.lodZoom, tr, tc, idx);

          if (tile && tile->width > 0 && tile->height > 0) {
            UpdateMinAltitude(tile->min_height);

            // Compute screen quad and cull
            TileQuad quad;
            if (ComputeTileQuad(*tile, proj, screenRect, quad)) {
              m_program->Use();
              RenderTile(*tile, quad, metersPerPixel);
              visible_count++;
            }
          }
          else {
            RenderMissingTile(visible.lodZoom, tr, tc, screenRect, proj, info);
            m_program->Use();
            visible_count++;
          }
        }
        return visible_count < TILE_CACHE_CAPACITY;
      });
}

std::shared_ptr<DemTile>
TerrainRendererGLES::GetTile(unsigned lod, int tileRow, int tileCol, uint32_t priority) {
  const auto key = std::make_tuple(lod, tileRow, tileCol);

  const std::lock_guard Lock(m_cacheMutex);
  if (const auto* cached = m_tileCache.Get(key)) {
    return *cached;
  }
  m_tileLoader->requestData(key, priority);
  return nullptr;
}

std::shared_ptr<DemTile>
TerrainRendererGLES::CreateTile(unsigned lod, int tileRow, int tileCol) {
  auto displayMap = RasterTerrain::TerrainMap.get();
  if (!displayMap || !displayMap->isMapLoaded()) {
    return nullptr;
  }

  const TERRAIN_INFO& info = displayMap->GetTerrainInfo();
  const int16_t* demData = displayMap->GetTerrainMem();

  const int demCols = info.Columns;
  const int demRows = info.Rows;
  if (demCols <= 0 || demRows <= 0) {
    return nullptr;
  }

  const int zoomStep = std::max<int>(1, lod);
  const int overlap = TILE_OVERLAP * zoomStep;

  TileCoreRegion core;
  if (!ComputeTileCoreRegion(info, lod, tileRow, tileCol, core)) {
    return nullptr;
  }
  const int colCore0 = core.colCore0;
  const int rowCore0 = core.rowCore0;
  const int coreW = core.coreW;
  const int coreH = core.coreH;


  // Add overlap padding for seamless sampling
  const int col0 = std::max(0, colCore0 - overlap);
  const int row0 = std::max(0, rowCore0 - overlap);

  // texture size first (ceil), then the source extent derived from it
  const int texW = (std::min(demCols - col0, coreW + 2 * overlap) + zoomStep - 1) / zoomStep;
  const int texH = (std::min(demRows - row0, coreH + 2 * overlap) + zoomStep - 1) / zoomStep;
  if (texW <= 0 || texH <= 0) {
    return nullptr;
  }

  const int w = texW * zoomStep;   // exact multiple of zoomStep
  const int h = texH * zoomStep;

  if (w == 0 || h == 0) {
    return nullptr;
  }

  auto tile = std::make_shared<DemTile>();
  tile->lod = lod;
  tile->row = tileRow;
  tile->col = tileCol;
  tile->width = texW;
  tile->height = texH;

  // X: lon increases with col
  tile->uvScale  = glm::vec2(double(coreW) / w, double(coreH) / h);
  // Y flipped: lat decreases with row
  tile->uvOffset = glm::vec2(double(colCore0 - col0) / w,
                            double((row0 + h) - (rowCore0 + coreH)) / h);

  // Compute geographic bounds
  const double invDemCols = 1.0 / demCols;
  const double invDemRows = 1.0 / demRows;
  const double lonSpan = info.Right - info.Left;
  const double latSpan = info.Top - info.Bottom;

  auto lonAt = [&](int col) -> double {
    return info.Left + static_cast<double>(col) * invDemCols * lonSpan;
  };
  auto latAt = [&](int row) -> double {
    return info.Top - static_cast<double>(row) * invDemRows * latSpan;
  };

  const double fullLon0 = lonAt(col0);
  const double fullLon1 = lonAt(col0 + w);
  const double fullLat1 = latAt(row0);
  const double fullLat0 = latAt(row0 + h);

  const double coreLat0 = core.coreBounds.y;
  const double coreLat1 = coreLat0 + core.coreBounds.w;

  tile->bounds =
      glm::vec4(fullLon0, fullLat0, fullLon1 - fullLon0, fullLat1 - fullLat0);
  tile->core_bounds = core.coreBounds;

  // Calculate meters per texel for normal computation
  const double latCenter = coreLat0 + 0.5 * (coreLat1 - coreLat0);
  const double metersPerDegLon =
      METERS_PER_DEG_LAT * glm::cos(glm::radians(latCenter));
  const double degPerTexelLon = tile->bounds.z / texW;
  const double degPerTexelLat = tile->bounds.w / texH;

  constexpr auto eps = std::numeric_limits<float>::epsilon();
  tile->metersPerTexel = {
      std::max(static_cast<float>(degPerTexelLon * metersPerDegLon), eps),
      std::max(static_cast<float>(degPerTexelLat * METERS_PER_DEG_LAT), eps)
  };

  const size_t demStride = demCols;

  // Helper to safely access DEM data
  auto getHeight = [&](int r, int c) -> int16_t {
    const int srcRow = row0 + r * zoomStep;
    const int srcCol = col0 + c * zoomStep;
    if (srcRow < 0 || srcCol < 0 || srcRow >= demRows || srcCol >= demCols) {
      return TERRAIN_INVALID;
    }

    const int16_t v = demData[srcRow * demStride + srcCol];
    return (v > -1024 && v < 16384) ? v : TERRAIN_INVALID;
  };

  // Allocate height cache
  auto heightCache = std::make_unique<int16_t[]>(texW * texH);

  int16_t minH = std::numeric_limits<int16_t>::max();
  int16_t maxH = std::numeric_limits<int16_t>::min();

  rows_span<int16_t> height_array(heightCache.get(), texW);

  // First pass: fill cache + compute min/max
  for (int r = 0; r < texH; ++r) {
    auto height_row = height_array[r];
    for (int c = 0; c < texW; ++c) {
      const int16_t h = getHeight(r, c);
      height_row[c] = h;
      if (h != TERRAIN_INVALID) {
        minH = std::min(minH, h);
        maxH = std::max(maxH, h);
      }
    }
  }

  if (minH > maxH) {
    minH = maxH = 0;
  }

  tile->min_height = minH;
  tile->max_height = maxH;

  const float span = maxH - minH;
  const float step = span > 0.0f ? span / 255.0f : 1.0f;  // guard flat tiles

  // Second pass: generate texture
  //   R:	Height quantized with rounding, 0 to 255 over the tile range
  //   G:	Residual inside that step, mapped to 0..255
  //   B:	255 if valid, 0 if void
  auto textureData = std::make_unique<uint8_t[]>(texW * texH * 3);
  rows_span<uint8_t> texture_array(textureData.get(), texW * 3);

  for (int r = 0; r < texH; ++r) {
    auto texture_row = texture_array[r];
    auto height_row = height_array[r];

    for (int c = 0; c < texW; ++c) {
      const int idx = c * 3;
      const int16_t hC = height_row[c];

      uint8_t* px = std::next(texture_row, idx);

      if (hC == TERRAIN_INVALID) {
        std::fill_n(px, 3, 0);
        continue;
      }

      auto normalise = [](float v) -> float {
        return std::clamp(v, 0.0f, 255.0f);
      };

      // per pixel, hC valid:
      const float relative = hC - minH;
      const float q = normalise(std::round(relative / step));
      const float res = ((relative - q * step) / step) + 0.5f;  // in [0., 1.]

      px[0] = static_cast<uint8_t>(q);
      px[1] = static_cast<uint8_t>(std::lround(normalise((res) * 255.0f)));
      px[2] = 255;  // valid
    }
  }

  tile->SetTextureData(std::move(textureData));
  return tile;
}

void TerrainRendererGLES::CacheTile(const TileKey& key) {
  try {
    const uint64_t generation = m_tileMapGeneration.load();

    auto tile =
        CreateTile(std::get<0>(key), std::get<1>(key), std::get<2>(key));
    if (tile) {
      const std::lock_guard Lock(m_cacheMutex);
      if (generation != m_tileMapGeneration.load()) {
        return;
      }
      m_tileCache.Put(key, std::move(tile));
      MapWindow::RefreshMap();
    }
  }
  catch (std::exception& e) {
    DebugLog("Create terrain Tile: %s", e.what());
  }
}
