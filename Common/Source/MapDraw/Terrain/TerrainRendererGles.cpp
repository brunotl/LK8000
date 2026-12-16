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

#include "shaders/terrain.fragment.hpp"
#include "shaders/terrain.vertex.hpp"

#include "spiral_iterate.h"

#include <algorithm>
#include <cmath>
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

  // Cache uniform locations
  m_uniforms.projection = m_program->GetUniformLocation("u_projection");
  m_uniforms.translate = m_program->GetUniformLocation("u_translate");
  m_uniforms.demSampler = m_program->GetUniformLocation("u_demSampler");
  m_uniforms.colorRampSampler =
      m_program->GetUniformLocation("u_colorRampSampler");
  m_uniforms.demTexSize = m_program->GetUniformLocation("u_demTexSize");
  m_uniforms.invDemTexSize = m_program->GetUniformLocation("u_invDemTexSize");
  m_uniforms.sunVector = m_program->GetUniformLocation("u_sunVector");
  m_uniforms.doShading = m_program->GetUniformLocation("u_doShading");
  m_uniforms.tileHeightMin = m_program->GetUniformLocation("u_tileHeightMin");
  m_uniforms.tileHeightSpan = m_program->GetUniformLocation("u_tileHeightSpan");
  m_uniforms.invGlobalHeightRange =
      m_program->GetUniformLocation("u_invGlobalHeightRange");

  m_uniforms.showIsolines = m_program->GetUniformLocation("u_showIsolines");
  m_uniforms.contourInterval =
      m_program->GetUniformLocation("u_contourInterval");
  m_uniforms.invContourInterval =
      m_program->GetUniformLocation("u_invContourInterval");

  m_uniforms.autoContrast = m_program->GetUniformLocation("u_autoContrast");
  m_uniforms.slopeScale = m_program->GetUniformLocation("u_slopeScale");

  m_uniforms.texelsPerPixel = m_program->GetUniformLocation("u_texelsPerPixel");
  m_uniforms.contourFade = m_program->GetUniformLocation("u_contourFade");
  m_uniforms.shadeStep = m_program->GetUniformLocation("u_shadeStep");
  m_uniforms.invShadeRadius = m_program->GetUniformLocation("u_invShadeRadius");
  m_uniforms.demUvScale = m_program->GetUniformLocation("u_demUvScale");
  m_uniforms.demUvOffset = m_program->GetUniformLocation("u_demUvOffset");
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

  // Project to screen coordinates
  outQuad.vertices[0] = proj.ToScreen<FloatPoint>({lat1, lon0});  // TL
  outQuad.vertices[1] = proj.ToScreen<FloatPoint>({lat0, lon0});  // BL
  outQuad.vertices[2] = proj.ToScreen<FloatPoint>({lat1, lon1});  // TR
  outQuad.vertices[3] = proj.ToScreen<FloatPoint>({lat0, lon1});  // BR
  outQuad.coreBounds = tile.core_bounds;

  // Cull using AABB
  const AABB aabb = ComputeAABB(outQuad.vertices);
  return aabb.Intersects(screenRect);
}

void TerrainRendererGLES::RenderTile(DemTile& tile, const TileQuad& quad, const FloatPoint& metersPerPixel) {
  // Bind DEM texture
  glActiveTexture(GL_TEXTURE0);
  auto texture = tile.GetTexture();
  if (!texture) {
    return;
  }
  texture->Bind();
  glUniform1i(m_uniforms.demSampler, 0);

  // Set tile-specific uniforms
  glUniform1f(m_uniforms.tileHeightMin, static_cast<float>(tile.min_height));
  glUniform1f(m_uniforms.tileHeightSpan,
              static_cast<float>(tile.max_height - tile.min_height));

  glUniform2f(m_uniforms.demTexSize, static_cast<float>(tile.width), static_cast<float>(tile.height));
  glUniform2f(m_uniforms.invDemTexSize, 1.0f / tile.width, 1.0f / tile.height);

  glUniform2f(m_uniforms.slopeScale, 1.25 / tile.metersPerTexel.x, 1.25 / tile.metersPerTexel.y);

  glUniform2f(m_uniforms.demUvScale,  tile.uvScale.x,  tile.uvScale.y);
  glUniform2f(m_uniforms.demUvOffset, tile.uvOffset.x, tile.uvOffset.y);

  // tile.bounds = {minLon, minLat, lonSpan, latSpan} (= boundsFull)
  const double latCenter = tile.bounds.y + tile.bounds.w * 0.5;
  const double degPerTexelLon = tile.bounds.z / static_cast<double>(tile.width);
  const double degPerTexelLat =
      tile.bounds.w / static_cast<double>(tile.height);

  // deg -> meters at tile center latitude (convergence of meridians matters)
  const double rad = latCenter * PI / 180.0;
  const double metersPerDegLat =
      111132.92 - 559.82 * std::cos(2.0 * rad) + 1.175 * std::cos(4.0 * rad);
  const double metersPerDegLon =
      111412.84 * std::cos(rad) - 93.5 * std::cos(3.0 * rad);

  const float texelsPerPixel =
      std::clamp(static_cast<float>(std::max(
                     metersPerPixel.x / (degPerTexelLon * metersPerDegLon),
                     metersPerPixel.y / (degPerTexelLat * metersPerDegLat))),
                 1.0f / 64.0f, 64.0f);
  glUniform1f(m_uniforms.texelsPerPixel, texelsPerPixel);


  const float R =
      std::clamp(std::max(2.0f, texelsPerPixel), 1.0f, TILE_OVERLAP - 1.0f);
  const float fade = 1.0f - glm::smoothstep(1.0f, 3.0f, texelsPerPixel);

  glUniform1f(m_uniforms.contourFade, fade);

  glUniform2f(m_uniforms.shadeStep, R / static_cast<float>(tile.width), R / static_cast<float>(tile.height));       // texW/texH = DEM texture size
  glUniform1f(m_uniforms.invShadeRadius, 0.5f / R);

  // Build vertex data: position (x,y) + UV (u,v)
  const GLfloat vertices[] = {
      quad.vertices[0].x, quad.vertices[0].y, 0.0f, 0.0f,  // TL
      quad.vertices[1].x, quad.vertices[1].y, 0.0f, 1.0f,  // BL
      quad.vertices[2].x, quad.vertices[2].y, 1.0f, 0.0f,  // TR
      quad.vertices[3].x, quad.vertices[3].y, 1.0f, 1.0f,  // BR
  };

  if (!m_vbo) {
    m_vbo = std::make_unique<GLArrayBuffer>();
  }
  m_vbo->Load(sizeof(vertices), vertices);
  m_vbo->Bind();

  constexpr int stride = 4 * sizeof(GLfloat);
  glVertexAttribPointer(OpenGL::Attribute::POSITION, 2, GL_FLOAT, GL_FALSE,
                        stride, nullptr);
  glEnableVertexAttribArray(OpenGL::Attribute::POSITION);

  glVertexAttribPointer(OpenGL::Attribute::TEXCOORD, 2, GL_FLOAT, GL_FALSE,
                        stride, reinterpret_cast<void*>(2 * sizeof(GLfloat)));
  glEnableVertexAttribArray(OpenGL::Attribute::TEXCOORD);

  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  glDisableVertexAttribArray(OpenGL::Attribute::TEXCOORD);
  glDisableVertexAttribArray(OpenGL::Attribute::POSITION);
}

void TerrainRendererGLES::Draw(LKSurface& Surface, const PixelRect& screenRect,
                               const ScreenProjection& proj, double sunazimuth, double sunelevation) {
  // Signal a new frame to the tile loader for priority handling.
  m_tileLoader->next_frame();

  // Clear background
  // TODO: this could be optimized by only clearing the regions that need it
  Surface.FillRect(&screenRect, MapWindow::hInvBackgroundBrush[BgMapColor]);

  if (!m_program) {
    return;
  }

  auto displayMap = RasterTerrain::TerrainMap.get();

  const int16_t* demData = displayMap ? displayMap->GetTerrainMem() : nullptr;
  if (!demData) {
    return;
  }

  // Invalidate cache if map changed
  if (m_cachedMap.lock() != displayMap) {
    m_cachedMap = displayMap;
    m_tileLoader->Clear();
    m_tileCache.Clear();
  }

  const TERRAIN_INFO& info = displayMap->GetTerrainInfo();
  // Calculate visible region and LOD
  VisibleRegion visible = CalculateVisibleRegion(screenRect, proj, info);

  // Update rendering state
  UpdateColorRampTexture();

  // Bind shader program
  m_program->Use();

  // Set global uniforms
  glUniformMatrix4fv(m_uniforms.projection, 1, GL_FALSE,
                     glm::value_ptr(OpenGL::projection_matrix));
  glUniform2f(m_uniforms.translate, OpenGL::translate.x, OpenGL::translate.y);

  // Iso-lines settings
  glUniform1i(m_uniforms.showIsolines, DrawIsoLines());
  const FloatPoint& metersPerPixel = proj.GetMetersPerPixel();
  const float contourInterval = ContourInterval(Length(metersPerPixel));
  glUniform1f(m_uniforms.contourInterval, contourInterval);
  glUniform1f(m_uniforms.invContourInterval, 1.0f / contourInterval);

  // Pass contrast to shader (whiteness handled in Color Ramp)
  CalculateAutoContrast(MapWindow::zoom.RealScale());
  glUniform1f(m_uniforms.autoContrast, static_cast<float>(GetContrast()) / 128.0f);

  // Shading settings
  bool doShading = DoShading();
  glUniform1i(m_uniforms.doShading, doShading);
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
    glUniform3fv(m_uniforms.sunVector, 1, glm::value_ptr(sunVector));
  }

  // Bind color ramp texture
  glActiveTexture(GL_TEXTURE1);
  if (m_colorRampTexture) {
    m_colorRampTexture->Bind();
  }
  glUniform1i(m_uniforms.colorRampSampler, 1);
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
  glUniform1f(m_uniforms.invGlobalHeightRange,
              std::abs(heightRange) > 1.0e-6f ? 1.0f / heightRange : 0.0f);

  const unsigned effectiveTilePx = TILE_SIZE * visible.lodZoom;
  const int tileCol0 = visible.col0 / effectiveTilePx;
  const int tileCol1 = visible.col1 / effectiveTilePx;
  const int tileRow0 = visible.row0 / effectiveTilePx;
  const int tileRow1 = visible.row1 / effectiveTilePx;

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
              RenderTile(*tile, quad, metersPerPixel);
              visible_count++;
            }
          }
          else {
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
  const int effectiveTilePx = TILE_SIZE * zoomStep;

  const int overlap = TILE_OVERLAP * zoomStep;

  // Calculate core tile region (without overlap)
  const int colCore0 = tileCol * effectiveTilePx;
  const int rowCore0 = tileRow * effectiveTilePx;

  const auto coreW = std::min(demCols - colCore0, effectiveTilePx);
  const auto coreH = std::min(demRows - rowCore0, effectiveTilePx);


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

  const double coreLon0 = lonAt(colCore0);
  const double coreLon1 = lonAt(colCore0 + coreW);
  const double coreLat1 = latAt(rowCore0);
  const double coreLat0 = latAt(rowCore0 + coreH);

  tile->bounds =
      glm::vec4(fullLon0, fullLat0, fullLon1 - fullLon0, fullLat1 - fullLat0);
  tile->core_bounds =
      glm::vec4(coreLon0, coreLat0, coreLon1 - coreLon0, coreLat1 - coreLat0);

  // Calculate meters per texel for normal computation
  const double latCenter = coreLat0 + 0.5 * (coreLat1 - coreLat0);
  const double metersPerDegLon =
      METERS_PER_DEG_LAT * glm::cos(glm::radians(latCenter));
  const double degPerTexelLon = tile->bounds.z / texW;
  const double degPerTexelLat = tile->bounds.w / texH;

  tile->metersPerTexel = glm::vec2(degPerTexelLon * metersPerDegLon,
                                   degPerTexelLat * METERS_PER_DEG_LAT);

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
    auto tile =
        CreateTile(std::get<0>(key), std::get<1>(key), std::get<2>(key));
    if (tile) {
      const std::lock_guard Lock(m_cacheMutex);
      m_tileCache.Put(key, std::move(tile));
      MapWindow::RefreshMap();
    }
  }
  catch (std::exception& e) {
    DebugLog("Create terrain Tile: %s", e.what());
  }
}
