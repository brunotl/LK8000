/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   TerrainRendererMemory.h
 */

#ifndef _MapDraw_Terrain_TerrainRenderer_memory_h_
#define _MapDraw_Terrain_TerrainRenderer_memory_h_
#include <memory>
#include <cassert>
#include "ColorRamps.h"
#include "TerrainRenderer.h"
#include "Screen/Point.hpp"
#include "MessageLog.h"
#include "Terrain/STScreenBuffer.h"
#include "Terrain/STHeightBuffer.h"
#include "Asset.hpp"


#if (defined(__ARM_NEON) || defined(__ARM_NEON__))
 #if !GCC_OLDER_THAN(5,0)
  #include <arm_neon.h>
 #else
  /**
   * GCC 4.8 (kobo) & 4.9 (openvario) has the same problem :
   * 
   * ..../include/arm_neon.h:2769:57: internal compiler error: in copy_to_mode_reg, at explow.c:665
   *    return (int16x4_t)__builtin_neon_vmaxv4hi (__a, __b, 1);
   */
  #warning "too old compiler, optimized terrain drawing disabled"
 #endif
#endif
// map scale is approximately 2 points on the grid
// therefore, want one to one mapping if mapscale is 0.5
// there are approx 30 pixels in mapscale
// 240/DTQUANT resolution = 6 pixels per terrain
// (mapscale/30)  km/pixels
//        0.250   km/terrain
// (0.25*30/mapscale) pixels/terrain
//  mapscale/(0.25*30)
//  mapscale/7.5 terrain units/pixel
//
// this is for TerrainInfo.StepSize = 0.0025;

//
// Returning from constructor without setting terrain_ready will result in no draw terrain.
//
class TerrainRendererMemory : public TerrainRenderer {
 public:
  TerrainRendererMemory() = default;

 private:
  PixelSize _size = {};

  unsigned int dtquant;
  unsigned int epx;  // step size used for slope calculations

  double pixelsize_d;

#ifdef USE_TERRAIN_BLUR
// only used if blur...
    int blursize;
#endif
    std::unique_ptr<CSTScreenBuffer> screen_buffer;
    std::unique_ptr<CSTHeightBuffer> height_buffer;
    std::unique_ptr<int16_t[]> prev_iso_band;
    std::unique_ptr<int16_t[]> current_iso_band;

    BGRColor color_table[128][256] = {};

    const TerrainColorRamp* lastColorRamp = nullptr;


    unsigned last_height_scale;
    double last_terrain_whiteness;
    short last_auto_contrast;

    unsigned height_scale; // scale factor  ((height - height_min) << height_scale) must be in [0 - 255] range
    int16_t height_min = 0; // lower height visible terrain
    int16_t height_max = 0; // highter height visible terrain

    bool DoShading() const override;

    void Height(const RasterPoint& offset, const ScreenProjection& _Proj);

    /**
     * Attention ! never call this without check if map is loaded.
     *
     * template avoid to test if interpolation is needed for each pixel.
     */
    template<typename GetHeight_t>
    void FillHeightBuffer(const int X0, const int Y0, const int X1, const int Y1, GetHeight_t GetHeight) {
        // fill the buffer
        assert(height_buffer && height_buffer->GetBuffer());

        const double PanLatitude = MapWindow::GetPanLatitude();
        const double PanLongitude = MapWindow::GetPanLongitude();
        const double InvDrawScale = MapWindow::GetAlternateDrawScale() / 1024.0;
        const double DisplayAngle = MapWindow::GetDisplayAngle();

        const int cost = ifastcosine(DisplayAngle);
        const int sint = ifastsine(DisplayAngle);

        const double cos_val = std::cos(PanLatitude * DEG_TO_RAD);
        const double cospanlat = 1.0 / std::max(cos_val, 1e-10);

        const double ac2 = sint*InvDrawScale;
        const double ac3 = cost*InvDrawScale;

        height_scale = 0;

        // we need local variable for compatibility with all implementation of opemmp reduction
        int16_t _height_min = std::numeric_limits<int16_t>::max();
        int16_t _height_max = std::numeric_limits<int16_t>::min();

        const size_t col_count = height_buffer->GetWidth();
        const size_t row_count = height_buffer->GetHeight();

        const double ydtquant = -1.0 * dtquant;
        const double xdtquant = cospanlat * dtquant;

        const auto& terrain_ramp = TerrainColorRamps::at(TerrainRamp);

#if defined(_OPENMP)
        #pragma omp parallel for reduction(max : _height_max) reduction(min : _height_min)
#endif
        for (size_t iy = 0; iy < row_count; ++iy) {
            int16_t *height_row = height_buffer->GetRow(iy);

            const int y = Y0 + (iy * dtquant);

            // Precompute some row-specific values
            const double y_ac3 = y * ac3;
            const double y_ac2_cospanlat = y * ac2 * cospanlat;

            const double ac1 = PanLatitude - y_ac3;
            const double cc1 = y_ac2_cospanlat;

            // Precompute starting values for Y and X
            double Y = ac1 - X0 * ac2;
            double X = PanLongitude + cospanlat * X0 * ac3 - cc1;

            // Precompute increments
            const double dY = ydtquant * ac2;
            const double dX = xdtquant * ac3;

            for (size_t ix = 0; ix < col_count; ++ix) {
                int16_t& hDst = height_row[ix];

                /*
                 * Terrain height can be negative.
                 * do not clip height to 0 here, otherwise all height below 0
                 * will be painted like sea if topology does not contains coast_area
                 *
                 * all height will be sifted by #height_min in #TerrainRenderer::Slope method for ColorRamp lookup.
                 */
                hDst = GetHeight(Y, X);

                if (hDst != TERRAIN_INVALID) {
                    _height_min = std::min(_height_min, hDst);
                    _height_max = std::max(_height_max, hDst);
                }

                // Increment for next column
                Y += dY;
                X += dX;
            }
        }
        height_min = _height_min;
        height_max = _height_max;

        if (!terrain_ramp.useMinAlt) {
          // if ColorRamp is not relative to min height of visible terrain, we only use negative height_min.
          height_min = std::min<int16_t>(0, height_min);
        }

        if (TerrainRamp == 13) { // GA Relative
            if (!GPS_INFO.NAVWarning) {
                if (CALCULATED_INFO.Flying) {
                    height_min = static_cast<int16_t>(GPS_INFO.Altitude - 150); // 500ft
                } else {
                    height_min = static_cast<int16_t>(GPS_INFO.Altitude + 100); // 330ft
                }
            } else {
                height_min += 150;
            }
        }

        const int16_t height_span = height_max - height_min;
        while((height_span >> height_scale) >= 255) {
          ++height_scale;
        }
    }


#if (defined(__ARM_NEON) || defined(__ARM_NEON__)) && !GCC_OLDER_THAN(5,0)
    template<typename T>
    T GetIsoLineColor(int16x8_t height) const {
        return T{
            GetIsoLineColor(vgetq_lane_s16(height, 0)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 1)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 2)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 3)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 4)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 5)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 6)).value.GetNativeValue(),
            GetIsoLineColor(vgetq_lane_s16(height, 7)).value.GetNativeValue()
        };
    }

    /**
     * drawIsoLinePixel : we need 2 specialisation
     *  - first is for 16bit Color ( android, openvario ... )
     *  - second is for 8bit Color ( Kobo )
     */
    template<typename Color_t>
    std::enable_if_t<(sizeof(Color_t) == sizeof(int16_t))>
    drawIsoLinePixel(Color_t *pixel_src, int16x8_t height, uint16x8_t mask) const {
      uint16x8_t line_color = GetIsoLineColor<uint16x8_t>(height);
      uint16_t* screen_ptr = reinterpret_cast<uint16_t*>(pixel_src);
      uint16x8_t mask_line = vmvnq_u16(mask);
      uint16x8_t pixel = vld1q_u16(screen_ptr);
      pixel = (pixel&mask) | (line_color&mask_line);
      vst1q_u16(screen_ptr, pixel);
    }

    template<typename Color_t>
    std::enable_if_t<(sizeof(Color_t) == sizeof(int8_t))>
    drawIsoLinePixel(Color_t *pixel_src, int16x8_t height, uint16x8_t mask) const {
        uint8x8_t line_color = GetIsoLineColor<uint8x8_t>(height);
        uint8_t* screen_ptr = reinterpret_cast<uint8_t*>(pixel_src);
        uint8x8_t mask_color = vmovn_u16(mask);
        uint8x8_t mask_line = vmvn_u8(mask_color);
        uint8x8_t pixel = vld1_u8(screen_ptr);
        pixel = (pixel&mask_color) | (line_color&mask_line);
        vst1_u8(screen_ptr, pixel);
    }

#endif

    void Slope_shading(const int sx, const int sy, const int sz);
    void Slope();
    void FixOldMapWater();
    void DrawIsoLine();

    inline
    const BGRColor& GetColor(int16_t height, int mag = 0) const {
        assert(mag >= -64 && mag <= 63);
        assert(height >= 0 && height <= 255);
        return color_table[mag + 64][height];
    }

    inline
    void SetColor(int16_t height, int mag, BGRColor&& color) {
        assert(mag >= -64 && mag <= 63);
        assert(height >= 0 && height <= 255);
        color_table[mag + 64][height] = std::forward<BGRColor>(color);
    }

    static BGRColor GetInvalidColor() {
      return IsDithered()
                 ? BGRColor(255, 255, 255) // White terrain invalid
                 : BGRColor(194, 223, 197); // LCD green terrain invalid
    }

    const BGRColor GetIsoLineColor(int16_t height) const {
        return GetColor(height, -64);
    }

public:
    void ColorTable();

    void Draw(LKSurface& Surface, const PixelRect& rc,
              const ScreenProjection& proj, double sunazimuth, double sunelevation) override;
};

#endif // _MapDraw_Terrain_TerrainRenderer_memory_h_
