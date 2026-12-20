/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights

   $Id: Terrain.cpp,v 8.6 2010/12/17 02:02:27 root Exp root $
 */

#include "externs.h"
#include "Terrain.h"
#include "RasterTerrain.h"
#include "Terrain/STScreenBuffer.h"
#include "Terrain/STHeightBuffer.h"
#include "RGB.h"
#include "Multimap.h"
#include "../Draw/ScreenProjection.h"
#include "NavFunctions.h"
#include "Kobo/Model.hpp"
#include "Asset.hpp"
#include "Screen/Point.hpp"

#include "Terrain/ColorRamps.h"
#ifdef USE_GLSL
#include "Terrain/TerrainRendererGles.h"
#else
#include "Terrain/TerrainRendererMemory.h"
#endif

#include <utility>
#include <type_traits>
#include <memory>

extern bool FastZoom;

namespace {

std::unique_ptr<TerrainRenderer> trenderer;

/**
 * @return true if all terrain parameters are same, false if one or more change
 */
bool UpToDate(short TerrainContrast, short TerrainBrightness, short TerrainRamp, short Shading, const ScreenProjection& _Proj) {

    static short old_TerrainContrast(TerrainContrast);
    static short old_TerrainBrightness(TerrainBrightness);
    static bool old_AutoContrast(AutoContrast);
    static short old_TerrainRamp(TerrainRamp);
    static short old_Shading(Shading);
    static double old_TerrainWhiteness(TerrainWhiteness);
    static ScreenProjection old_ScreenProjection(_Proj);

    if( old_ScreenProjection != _Proj
            || old_TerrainWhiteness != TerrainWhiteness
            || old_TerrainContrast != TerrainContrast
            || old_TerrainBrightness != TerrainBrightness
            || old_AutoContrast != AutoContrast
            || old_TerrainRamp != TerrainRamp
            || old_Shading != Shading ) {

        old_TerrainContrast = TerrainContrast;
        old_TerrainBrightness = TerrainBrightness;
        old_AutoContrast = AutoContrast;
        old_TerrainWhiteness = TerrainWhiteness;
        old_TerrainRamp = TerrainRamp;
        old_Shading = Shading;
        old_ScreenProjection = _Proj;

        return false;
    }

    return true;
}

} // namespace

#ifdef USE_GLSL
using ActiveTerrainRenderer = TerrainRendererGLES;
#else
using ActiveTerrainRenderer = TerrainRendererMemory;
#endif

bool DrawTerrain(LKSurface& Surface, const RECT& rc,
                 const ScreenProjection& _Proj,
                 double sunazimuth, double sunelevation)
{
    // TODO feature: sun-based rendering option
    const std::lock_guard lock(CritSec_TerrainDataGraphics);

    if (!RasterTerrain::isTerrainLoaded()) {
        return false;
    }

    try {
        if (!trenderer) {
            trenderer = std::make_unique<ActiveTerrainRenderer>();
        }
    }
    catch (std::exception& e) {
        StartupStore(_T("Failed to create terrain renderer: %s"), e.what());
        trenderer = nullptr;
        return false;
    }

    if(trenderer->IsDirty() || (!UpToDate(TerrainContrast, TerrainBrightness, TerrainRamp, Shading, _Proj))) {
        trenderer->SetDirty();
    }

    // Draw method now handles all setup internally.
    trenderer->Draw(Surface, PixelRect(rc), _Proj, sunazimuth, sunelevation);

    return true;
}

void CloseTerrainRenderer() {
  const std::lock_guard lock(CritSec_TerrainDataGraphics);
  trenderer = nullptr;
}

