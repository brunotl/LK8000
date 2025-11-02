/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   TerrainRenderer.cpp
 */

#include "externs.h"
#include "TerrainRenderer.h"
#include "ColorRamps.h"
#include "Globals.h"

bool TerrainRenderer::DoShading() const {
  //
  // Choose the scale threshold for disabling shading. This happens at low
  // zoom levels. Values are in RealScale. Imperial and nautical distance
  // units are using it too. For CE it is also a matter of CPU, reducing
  // calculations for low zoom. For the rest of platforms, if using
  // AUTOCONTRAST this value may be rised up to 18 or more.
  //
#ifdef UNDER_CE
  // After 7.5Km zoom
  constexpr double NOSHADING_REALSCALE = 5.4;
#else
  // After 20Km  zoom 14.3
  constexpr double NOSHADING_REALSCALE = 14.3;
#endif
  const double auto_contrast = AutoContrast ? 18.0 : NOSHADING_REALSCALE;

  if (MapWindow::zoom.RealScale() > auto_contrast) {
    return false;
  }
  return Shading && TerrainColorRamps::at(TerrainRamp).doShading;
}

void TerrainRenderer::CalculateAutoContrast(double realScale) {
  // If AutoContrast is disabled: do not change outBrightness and simply
  // return the provided currentContrast.
  if (!AutoContrast) {
    m_contrastBrightness.contrast = TerrainContrast;
    m_contrastBrightness.brightness = 218;
    return;
  }


  //
  // The more you zoom in (lower RealScale), the more you rise contrast and brightness.
  // More details are visible at high zoom levels, automatically, and shading artifacts are not
  // appearing at low zoom.
  // Linear scaling not giving good enough results, going manual here.
  //

  // 100->255 %  (1:2.55) :
  // 10=25.5 15=38 20=51 25=64 30=76.5 40=102 45=114 50=127.5 60=153 65=166 70=178.5 75=191 80=204 85=218 90=229

  struct Level { 
    double threshold;
    ContrastBrightness data;
  };

  constexpr std::array<Level, 10> levels = {{
      {10.8, {51, 114}}, // 20 km and up 20 45
      {7.2, {64, 128}}, // 15 km   25 50
      {5.4, {64, 128}}, //  10 km  25 50
      {3.58, {64, 166}}, // 7.5 km  25 65
      {2.55, {102, 179}}, // 5.0 km  40 70
      {1.43, {128, 179}}, // 3.5 km  50 70
      {1.1, {179, 191}}, // 2.0 km  70 75
      {0.72, {204, 191}}, // 1.5 km  80 75
      {0.54, {204, 204}}, // 1.0 km  80 80
      {0.0, {218, 218}} //  < 1km  85 85
  }};

  for (const auto& L : levels) {
    if (realScale > L.threshold) {
      m_contrastBrightness = L.data;
      return;
    }
  }
  m_contrastBrightness = levels.back().data;
}
