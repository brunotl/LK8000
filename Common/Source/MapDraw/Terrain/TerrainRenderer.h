/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   TerrainRenderer.h
 */

#pragma once

struct RasterPoint;
struct PixelSize;
struct PixelRect;
class LKSurface;
class ScreenProjection;

class TerrainRenderer {
  TerrainRenderer(const TerrainRenderer&) = delete;
  TerrainRenderer& operator=(const TerrainRenderer&) = delete;
  TerrainRenderer(TerrainRenderer&&) = delete;
  TerrainRenderer& operator=(TerrainRenderer&&) = delete;

 public:
  TerrainRenderer() = default;
  virtual ~TerrainRenderer() = default;

  void SetDirty(bool dirty = true) {
    m_dirty = dirty;
  }
  bool IsDirty() const {
    return m_dirty;
  }

  virtual void Draw(LKSurface& Surface, const PixelRect& rc,
                    const ScreenProjection& proj, double sunazimuth, double sunelevation) = 0;

 protected:                    

  short GetBrightness() const {
    return m_contrastBrightness.brightness;
  }

  short GetContrast() const {
    return m_contrastBrightness.contrast;
  }

  void CalculateAutoContrast(double realScale);

  virtual bool DoShading() const;

 private:
  struct ContrastBrightness {
    short contrast = 0;
    short brightness = 0;
  };

  ContrastBrightness m_contrastBrightness;

  bool m_dirty = true;
};
