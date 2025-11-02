/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   TerrainRendererMemory.cpp
 */

#include "externs.h"
#include "TerrainRendererMemory.h"
#include "RasterTerrain.h"
#include "Draw/ScreenProjection.h"
#include "NavFunctions.h"
#include "Util/Clamp.hpp"
#include "Multimap.h"

namespace {

// JMW: if zoomed right in (e.g. one unit is larger than terrain
// grid), then increase the step size to be equal to the terrain
// grid for purposes of calculating slope, to avoid shading problems
// (gridding of display) This is why epx is used instead of 1
// previously.  for large zoom levels, epx=1

int16_t IsoBand(int16_t height, int zoom) {
  return (std::max<int16_t>(0, height)) >> (6 + zoom);  // 64m, can't be smaller to avoid uint8_t overflow.
  // return (std::max<int16_t>(0, height)) >> (7 + zoom); // 128m
  // return (std::max<int16_t>(0, height)) >> 8; // 256m
}

#if (defined(__ARM_NEON) || defined(__ARM_NEON__)) && !GCC_OLDER_THAN(5, 0)

int16x8_t IsoBand(int16x8_t height, int zoom) {
  int16x8_t h = vmaxq_s16(height, vdupq_n_s16(0));
  return vshlq_s16(h, vdupq_n_s16(-(6 + zoom)));
}

#endif

}  // namespace

bool TerrainRendererMemory::DoShading() const {
  assert(height_buffer && height_buffer->GetBuffer());

  const size_t ixs = height_buffer->GetWidth();
  const size_t iys = height_buffer->GetHeight();

  if (epx > std::min(ixs, iys) / 4U) {
    return false;
  }
  return TerrainRenderer::DoShading();
}

void TerrainRendererMemory::Height(const RasterPoint& offset,
                                   const ScreenProjection& _Proj) {
  assert(height_buffer && height_buffer->GetBuffer());

  const std::lock_guard lock(RasterTerrain::mutex);

  auto DisplayMap = RasterTerrain::TerrainMap.get();
  assert(DisplayMap && DisplayMap->isMapLoaded());
  if (!DisplayMap || !DisplayMap->isMapLoaded()) {
    return;
  }

  const int X0 = dtquant / 2;
  const int Y0 = dtquant / 2;
  const int X1 = X0 + dtquant * height_buffer->GetWidth();
  const int Y1 = Y0 + dtquant * height_buffer->GetHeight();

  const RasterPoint ScreenCenter = {
    (X0 + X1) / 2,
    (Y0 + Y1) / 2
  };
  const GeoPoint GeoCenter = _Proj.ToGeoPoint(ScreenCenter);

  const RasterPoint ScreenNearby = {
    ScreenCenter.x + static_cast<PixelScalar>(dtquant),
    ScreenCenter.y + static_cast<PixelScalar>(dtquant)
  };
  const GeoPoint GeoNearby = _Proj.ToGeoPoint(ScreenNearby);

  pixelsize_d = GeoCenter.Distance(GeoNearby) / 2.0;

  // set resolution
  DisplayMap->SetFieldRounding(
      std::abs(GeoCenter.longitude - GeoNearby.longitude) / 3,
      std::abs(GeoCenter.latitude - GeoNearby.latitude) / 3);

  epx = DisplayMap->GetEffectivePixelSize(&pixelsize_d, GeoCenter.latitude,
                                          GeoCenter.longitude);
  epx = std::max(
      4u, (epx / 4u) * 4u);  // "epx" must be divisible by 4 for compatibility
                             // with ARM NEON vectorized shadding algorithm

  RasterPoint orig = RasterPoint(MapWindow::GetOrigScreen()) - offset;

  if (DisplayMap->interpolate()) {
    FillHeightBuffer(X0 - orig.x, Y0 - orig.y, X1 - orig.x, Y1 - orig.y,
                     [DisplayMap](const double& lat, const double& lon) {
                       return DisplayMap->GetFieldInterpolate(lat, lon);
                     });
  }
  else {
    FillHeightBuffer(X0 - orig.x, Y0 - orig.y, X1 - orig.x, Y1 - orig.y,
                     [DisplayMap](const double& lat, const double& lon) {
                       return DisplayMap->GetFieldFine(lat, lon);
                     });
  }
}

void TerrainRendererMemory::Slope_shading(const int sx, const int sy,
                                          const int sz) {
  assert(height_buffer && height_buffer->GetBuffer());
  assert(screen_buffer && screen_buffer->GetBuffer());

  const int hscale = std::max<int>(1, pixelsize_d);

  const size_t ixs = height_buffer->GetWidth();
  const size_t iys = height_buffer->GetHeight();

#if (defined(__ARM_NEON) || defined(__ARM_NEON__)) && !GCC_OLDER_THAN(5, 0)
  const float32_t p20_left_offset[] = {
      static_cast<float32_t>(epx), static_cast<float32_t>(epx + 1),
      static_cast<float32_t>(epx + 2), static_cast<float32_t>(epx + 3)};
  const float32x4_t v_p20_left_offset = vld1q_f32(p20_left_offset);

  const float32_t p20_right_offset[] = {static_cast<float32_t>(epx + ixs - 1),
                                        static_cast<float32_t>(epx + ixs - 2),
                                        static_cast<float32_t>(epx + ixs - 3),
                                        static_cast<float32_t>(epx + ixs - 4)};
  const float32x4_t v_p20_right_offset = vld1q_f32(p20_right_offset);

  const int32x4_t mag_0 = vmovq_n_s32(0);
  const int32x4_t mag_127 = vmovq_n_s32(127);

  const int16x4_t height_0 = vmov_n_s16(0);
  const int16x4_t height_255 = vmov_n_s16(255);
  const int16x4_t v_height_min = vmov_n_s16(height_min);
  const int16x4_t v_height_scale = vmov_n_s16(height_scale);

  const float32x4_t v_sx = vmovq_n_f32(sx);
  const float32x4_t v_sy = vmovq_n_f32(sy);
  const float32x4_t v_sz = vmovq_n_f32(sz);

  const unsigned int ixsleft = std::max(4u, epx);
  const unsigned int ixsright = ixs - std::max(4u, epx);

  for (unsigned y = 0; y < iys; y++) {
    BGRColor* screen_row = screen_buffer->GetRow(y);

    const unsigned prev_row_index = (y < epx) ? 0 : y - epx;
    const unsigned next_row_index = (y + epx >= iys) ? iys - 1 : y + epx;

    const int16_t* prev_row = height_buffer->GetRow(prev_row_index);
    const int16_t* curr_row = height_buffer->GetRow(y);
    const int16_t* next_row = height_buffer->GetRow(next_row_index);

    const float32_t p31 = next_row_index - prev_row_index;
    const float32_t p31s = p31 * hscale;

    // left side
    {
      const int16x4_t left = vmov_n_s16(*(curr_row));
      for (unsigned int x = 0; x < ixsleft; x += 4) {
        const int16x4_t up = vld1_s16(prev_row + x);
        const int16x4_t bottom = vld1_s16(next_row + x);
        const int16x4_t right = vld1_s16(curr_row + x + epx);

        const float32x4_t p20 = v_p20_left_offset + (float32_t)x;
        const float32x4_t p22 = vcvtq_f32_s32(vmovl_s16(right - left));
        const float32x4_t p32 = vcvtq_f32_s32(vmovl_s16(bottom - up));

        const float32x4_t dd0 = p22 * p31;
        const float32x4_t dd1 = p20 * p32;
        const float32x4_t dd2 = p20 * p31s;

        const float32x4_t sqr_mag = (dd0 * dd0 + dd1 * dd1 + dd2 * dd2);
        const float32x4_t inv_mag = vrsqrteq_f32(sqr_mag);
        const float32x4_t fmag =
            (dd2 * v_sz + dd0 * v_sx + dd1 * v_sy) * inv_mag;

        int32x4_t mag = vcvtq_s32_f32(fmag - v_sz);

        mag = mag + 64;
        mag = neon::clamp(mag, mag_0, mag_127);

        int16x4_t h = vld1_s16(curr_row + x);
        h = (h - v_height_min) >> v_height_scale;
        h = neon::clamp(h, height_0, height_255);

        screen_row[x] =
            color_table[vgetq_lane_s32(mag, 0)][vget_lane_s16(h, 0)];
        screen_row[x + 1] =
            color_table[vgetq_lane_s32(mag, 1)][vget_lane_s16(h, 1)];
        screen_row[x + 2] =
            color_table[vgetq_lane_s32(mag, 2)][vget_lane_s16(h, 2)];
        screen_row[x + 3] =
            color_table[vgetq_lane_s32(mag, 3)][vget_lane_s16(h, 3)];

        assert(x + 3 < ixs);
      }
    }
    // center
    for (unsigned int x = ixsleft; x < ixsright; x += 4) {
      const int16x4_t up = vld1_s16(prev_row + x);
      const int16x4_t bottom = vld1_s16(next_row + x);
      const int16x4_t left = vld1_s16(curr_row + x - epx);
      const int16x4_t right = vld1_s16(curr_row + x + epx);

      const float32_t p20 = epx + epx;
      const float32x4_t p22 = vcvtq_f32_s32(vmovl_s16(right - left));
      const float32x4_t p32 = vcvtq_f32_s32(vmovl_s16(bottom - up));

      const float32x4_t dd0 = p22 * p31;
      const float32x4_t dd1 = p20 * p32;
      const float32_t dd2 = p20 * p31s;

      const float32x4_t sqr_mag = (dd0 * dd0 + dd1 * dd1 + dd2 * dd2);
      const float32x4_t inv_mag = vrsqrteq_f32(sqr_mag);
      const float32x4_t fmag = (dd2 * v_sz + dd0 * v_sx + dd1 * v_sy) * inv_mag;

      int32x4_t mag = vcvtq_s32_f32(fmag - v_sz);

      mag = mag + 64;
      mag = neon::clamp(mag, mag_0, mag_127);

      int16x4_t h = vld1_s16(curr_row + x);
      h = (h - height_min) >> height_scale;
      h = neon::clamp(h, height_0, height_255);

      screen_row[x] = color_table[vgetq_lane_s32(mag, 0)][vget_lane_s16(h, 0)];
      screen_row[x + 1] =
          color_table[vgetq_lane_s32(mag, 1)][vget_lane_s16(h, 1)];
      screen_row[x + 2] =
          color_table[vgetq_lane_s32(mag, 2)][vget_lane_s16(h, 2)];
      screen_row[x + 3] =
          color_table[vgetq_lane_s32(mag, 3)][vget_lane_s16(h, 3)];

      assert(x + 3 < ixs);
    }
    // right side
    {
      const int16x4_t right = vmov_n_s16(*(curr_row + ixs - 1));
      for (unsigned int x = ixsright; x < (ixs - 3); x += 4) {
        const int16x4_t up = vld1_s16(prev_row + x);
        const int16x4_t bottom = vld1_s16(next_row + x);
        const int16x4_t left = vld1_s16(curr_row + x - epx);

        const float32x4_t p20 = v_p20_right_offset - (float32_t)x;
        const float32x4_t p22 = vcvtq_f32_s32(vmovl_s16(right - left));
        const float32x4_t p32 = vcvtq_f32_s32(vmovl_s16(bottom - up));

        const float32x4_t dd0 = p22 * p31;
        const float32x4_t dd1 = p20 * p32;
        const float32x4_t dd2 = p20 * p31s;

        const float32x4_t sqr_mag = (dd0 * dd0 + dd1 * dd1 + dd2 * dd2);
        const float32x4_t inv_mag = vrsqrteq_f32(sqr_mag);
        const float32x4_t fmag =
            (dd2 * v_sz + dd0 * v_sx + dd1 * v_sy) * inv_mag;

        int32x4_t mag = vcvtq_s32_f32(fmag - v_sz);

        mag = mag + 64;
        mag = neon::clamp(mag, mag_0, mag_127);

        int16x4_t h = vld1_s16(curr_row + x);
        h = (h - height_min) >> height_scale;
        h = neon::clamp(h, height_0, height_255);

        screen_row[x] =
            color_table[vgetq_lane_s32(mag, 0)][vget_lane_s16(h, 0)];
        screen_row[x + 1] =
            color_table[vgetq_lane_s32(mag, 1)][vget_lane_s16(h, 1)];
        screen_row[x + 2] =
            color_table[vgetq_lane_s32(mag, 2)][vget_lane_s16(h, 2)];
        screen_row[x + 3] =
            color_table[vgetq_lane_s32(mag, 3)][vget_lane_s16(h, 3)];

        assert(x + 3 < ixs);
      }
    }
  }
#else
#if defined(_OPENMP)
#pragma omp parallel for
#endif
  for (size_t y = 0; y < iys; y++) {
    BGRColor* screen_row = screen_buffer->GetRow(y);

    const unsigned prev_row_index = (y < epx) ? 0 : y - epx;
    const unsigned next_row_index = (y + epx >= iys) ? iys - 1 : y + epx;

    const int16_t* prev_row = height_buffer->GetRow(prev_row_index);
    const int16_t* curr_row = height_buffer->GetRow(y);
    const int16_t* next_row = height_buffer->GetRow(next_row_index);

    const float p31 = next_row_index - prev_row_index;
    const float p31s = p31 * hscale;

    for (size_t x = 0; x < ixs; ++x) {
      const size_t prev_col_index = (x < epx) ? 0 : x - epx;
      const size_t next_col_index = (x + epx >= ixs) ? ixs - 1 : x + epx;

      const int16_t& up = prev_row[x];
      const int16_t& bottom = next_row[x];
      const int16_t& left = curr_row[prev_col_index];
      const int16_t& right = curr_row[next_col_index];

      const int32_t p20 = next_col_index - prev_col_index;
      const int32_t p22 = right - left;
      const int32_t p32 = bottom - up;

      int32_t dd0 = p22 * p31;
      int32_t dd1 = p20 * p32;
      int32_t dd2 = p20 * p31s;

      // prevent overflow of magnitude calculation
      const int32_t scale = (dd2 / 512) + 1;
      dd0 /= scale;
      dd1 /= scale;
      dd2 /= scale;

      const uint32_t sqr_mag = (dd0 * dd0 + dd1 * dd1 + dd2 * dd2);
      int32_t mag = (dd2 * sz + dd0 * sx + dd1 * sy) / (isqrt4(sqr_mag) | 1);
      mag = std::clamp<int32_t>((mag - sz), -64, 63);  

      // when h is invalid, result is clamped to 255 so we have invalid terrain
      // color
      int16_t h = *(curr_row + x);
      h = ((h - height_min) >> height_scale);
      h = std::clamp<int16_t>(h, 0, 255);

      screen_row[x] = GetColor(h, mag);
    }
  }
#endif
}

void TerrainRendererMemory::Slope() {
  assert(height_buffer && height_buffer->GetBuffer());
  assert(screen_buffer && screen_buffer->GetBuffer());

  const size_t ixs = height_buffer->GetWidth();
  const size_t iys = height_buffer->GetHeight();

#if (defined(__ARM_NEON) || defined(__ARM_NEON__)) && !GCC_OLDER_THAN(5, 0)
  const int16x8_t qheight_0 = vmovq_n_s16(0);
  const int16x8_t qheight_255 = vmovq_n_s16(255);
  const int16x8_t qv_height_min = vmovq_n_s16(height_min);
  const int16x8_t qv_height_scale = vmovq_n_s16(height_scale);

  const int16x4_t height_0 = vmov_n_s16(0);
  const int16x4_t height_255 = vmov_n_s16(255);
  const int16x4_t v_height_min = vmov_n_s16(height_min);
  const int16x4_t v_height_scale = vmov_n_s16(height_scale);

#if defined(_OPENMP)
#pragma omp parallel for
#endif
  for (size_t y = 0; y < iys; ++y) {
    BGRColor* screen_row = screen_buffer->GetRow(y);
    const int16_t* height_row = height_buffer->GetRow(y);

    // first loop to vectorize using neon quad
    size_t x;
    for (x = 0; x < (ixs - 8); x += 8) {
      int16x8_t h = vld1q_s16(height_row + x);
      h = (h - qv_height_min) >> qv_height_scale;
      h = neon::clamp(h, qheight_0, qheight_255);

      screen_row[x] = GetColor(vgetq_lane_s16(h, 0));
      screen_row[x + 1] = GetColor(vgetq_lane_s16(h, 1));
      screen_row[x + 2] = GetColor(vgetq_lane_s16(h, 2));
      screen_row[x + 3] = GetColor(vgetq_lane_s16(h, 3));
      screen_row[x + 4] = GetColor(vgetq_lane_s16(h, 4));
      screen_row[x + 5] = GetColor(vgetq_lane_s16(h, 5));
      screen_row[x + 6] = GetColor(vgetq_lane_s16(h, 6));
      screen_row[x + 7] = GetColor(vgetq_lane_s16(h, 7));
    }
    // next to vectorize using neon
    for (; x < (ixs - 4); x += 4) {
      int16x4_t h = vld1_s16(height_row + x);
      h = (h - v_height_min) >> v_height_scale;
      h = neon::clamp(h, height_0, height_255);

      screen_row[x] = GetColor(vget_lane_s16(h, 0));
      screen_row[x + 1] = GetColor(vget_lane_s16(h, 1));
      screen_row[x + 2] = GetColor(vget_lane_s16(h, 2));
      screen_row[x + 3] = GetColor(vget_lane_s16(h, 3));
    }
    // end without vector
    for (; x < ixs; ++x) {
      int16_t h = *(height_row + x);
      h = ((unsigned)(h - height_min)) >> height_scale;
      h = std::clamp<int16_t>(h, 0, 255);

      screen_row[x] = GetColor(h);
    }
  }
#else
#if defined(_OPENMP)
#pragma omp parallel for
#endif
  for (size_t y = 0; y < iys; ++y) {
    BGRColor* screen_row = screen_buffer->GetRow(y);
    const int16_t* height_row = height_buffer->GetRow(y);

    for (size_t x = 0; x < ixs; ++x) {
      int16_t h = height_row[x];
      h = ((h - height_min) >> height_scale);
      h = std::clamp<int16_t>(h, 0, 255);
      screen_row[x] = GetColor(h);
    }
  }
#endif
}

void TerrainRendererMemory::FixOldMapWater() {
  // this exist only for compatibility with old topology file without water
  // shape in this case all altitude equal to zero are water. if topology file
  // contain water shape this fonction have zero overhead in this case.
  if (!LKWaterTopology) {
    const size_t ixs = height_buffer->GetWidth();
    const size_t iys = height_buffer->GetHeight();

    for (unsigned int y = 0; y < iys; ++y) {
      BGRColor* screen_row = screen_buffer->GetRow(y);
      const int16_t* height_row = height_buffer->GetRow(y);

      for (unsigned int x = 0; x < ixs; ++x) {
        int16_t h = height_row[x];
        screen_row[x] = (h == 0) ? BGRColor(85, 160, 255) : screen_row[x];
      }
    }
  }
}

void TerrainRendererMemory::DrawIsoLine() {
  assert(height_buffer && height_buffer->GetBuffer());
  assert(screen_buffer && screen_buffer->GetBuffer());

  const double current_scale = Units::FromDistance(MapWindow::zoom.Scale());
  if (current_scale >= 15000 || current_scale <= 100) {
    // No Iso line if zoom are too small or too huge
    return;
  }

  int zoom = ((current_scale >= 3500) ? 2 : ((current_scale >= 1000) ? 1 : 0));

  const size_t ixs = height_buffer->GetWidth();
  const size_t iys = height_buffer->GetHeight();

  if (!prev_iso_band) {
    // array used to store iso band value of previous row
    prev_iso_band = std::make_unique<int16_t[]>(ixs);
  }
  if (!current_iso_band) {
    // array used to store iso band value of current row
    //   this become previous row in next loop.
    current_iso_band = std::make_unique<int16_t[]>(ixs);
  }

  // initialize previous row with first height row
  std::transform(height_buffer->GetRow(0),
                 height_buffer->GetRow(1),
                 prev_iso_band.get(),
                 [&](int16_t h) {
                   return IsoBand(h, zoom);
                 });

  for (size_t y = 1; y < iys; ++y) {
    BGRColor* screen_row = screen_buffer->GetRow(y);
    const int16_t* height_row = height_buffer->GetRow(y);

    size_t x = 1;

#if (defined(__ARM_NEON) || defined(__ARM_NEON__)) && !GCC_OLDER_THAN(5, 0)

    // iso-band value of first column
    int16x8_t height = vld1q_s16(height_row);
    vst1q_s16(&prev_iso_band[0], IsoBand(height, zoom));

    const int16x8_t qheight_0 = vmovq_n_s16(0);
    const int16x8_t qheight_255 = vmovq_n_s16(255);
    const int16x8_t qv_height_min = vmovq_n_s16(height_min);
    const int16x8_t qv_height_scale = vmovq_n_s16(height_scale);

    for (; x < (ixs - 8); x += 8) {
      // iso band value of current pixel
      height = vld1q_s16(height_row + x);

      const int16x8_t h = IsoBand(height, zoom);
      vst1q_s16(&current_iso_band[x], h);

      const int16x8_t h1 = vld1q_s16(&prev_iso_band[x - 1]);  // top left value
      const int16x8_t h2 = vld1q_s16(&prev_iso_band[x]);      // top value
      const int16x8_t h3 = vld1q_s16(&current_iso_band[x - 1]);  // left value

      uint16x8_t mask =
          (vceqq_s16(h, h2) | vceqq_s16(h3, h1)) & vceqq_s16(h, h3);
      height = (height - qv_height_min) >> qv_height_scale;
      height = neon::clamp(height, qheight_0, qheight_255);
      drawIsoLinePixel<BGRColor>(&screen_row[x], height, mask);
    }
#else
    // iso band value of first column
    prev_iso_band[0] = IsoBand(height_row[0], zoom);
#endif

    for (; x < ixs; ++x) {
      // iso band value of current pixel
      const int16_t& h = current_iso_band[x] = IsoBand(height_row[x], zoom);

      const int16_t& h1 = prev_iso_band[x - 1];     // top left value
      const int16_t& h2 = prev_iso_band[x];         // top value
      const int16_t& h3 = current_iso_band[x - 1];  // left value

      int16_t height = (height_row[x] - height_min) >> height_scale;
      height = std::clamp<int16_t>(height, 0, 255);

      // apply marching squares algorithm :
      // https://en.wikipedia.org/wiki/Marching_squares#Disambiguation_of_saddle_points
      // 2 equal point are in same iso band, so one is above iso-line and the
      // other is bellow iso-line
      //  tips : to get thinner line we eliminate case [1011, 0111, 0100 1000]
      screen_row[x] = ((h == h2 || h3 == h1) && h == h3)
                          ? screen_row[x]
                          : GetIsoLineColor(height);
    }

    // swap prev & current iso band value
    // current become prev and old prev will be used for store value of next
    // row.
    std::swap(prev_iso_band, current_iso_band);
  }
}

void TerrainRendererMemory::ColorTable() {
  const auto& terrain_ramp = TerrainColorRamps::at(TerrainRamp);

  CalculateAutoContrast(MapWindow::zoom.RealScale());
  short auto_contrast = GetContrast();

  if (&terrain_ramp == lastColorRamp &&
      height_scale == last_height_scale &&
      last_terrain_whiteness == TerrainWhiteness &&
      last_auto_contrast == auto_contrast) {
    // no need to update the color table
    return;
  }

  lastColorRamp = &terrain_ramp;
  last_height_scale = height_scale;
  last_terrain_whiteness = TerrainWhiteness;
  last_auto_contrast = auto_contrast;

  const height_color_t& tshadow = terrain_ramp.shadow;
  const height_color_t& thighlight = terrain_ramp.highlight;

  for (int h = 0; h < 256; h++) {
    const TerrainColor height_color =
        ColorRampLookup(h << height_scale, terrain_ramp);

    for (int mag = -64; mag < 64; mag++) {
      // i=255 means TERRAIN_INVALID. Water is colored in Slope
      if (h == 255) {
        SetColor(h, mag, GetInvalidColor());
      }
      else {
        SetColor(h, mag,
                 BGRColor(terrain_lightness(
                     TerrainShading(tshadow, thighlight,
                                    mag * auto_contrast / 128, height_color),
                     TerrainWhiteness)));
      }
    }
  }
}

void TerrainRendererMemory::Draw(LKSurface& Surface, const PixelRect& rc,
                                 const ScreenProjection& proj,
                                 double sunazimuth, double sunelevation) {
  const PixelSize size = rc.GetSize();
  if (size != _size) {
    screen_buffer = nullptr;
    height_buffer = nullptr;
    _size = size;
    SetDirty();
  }

  if (IsDirty()) {
    if (!height_buffer || !screen_buffer) {
      dtquant = std::max(1U, TerrainQuantization());

#ifdef USE_TERRAIN_BLUR
      blursize = std::max(0U, (dtquant - 1U) / 2U);  // always 0
#endif
      /*
      screen_size  dtq  blur  res_x  res_y terrain_pixels
        320x240     1    0    320    240      76800
        640x480     2    0    320    240      76800
        960x720     3    1    320    240      76800
      */
      try {
        const int res_x = iround(size.cx / dtquant);
        const int res_y = iround(size.cy / dtquant);

        screen_buffer = std::make_unique<CSTScreenBuffer>(res_x, res_y);

        const size_t ixs = screen_buffer->GetCorrectedWidth();
        const size_t iys = screen_buffer->GetHeight();

        height_buffer = std::make_unique<CSTHeightBuffer>(ixs, iys);

        // Reset this, so ColorTable will reload colors
        lastColorRamp = nullptr;
        last_height_scale = 0;
        last_auto_contrast = 0;
      }
      catch (std::bad_alloc& e) {
        screen_buffer = nullptr;
        height_buffer = nullptr;

        const tstring error = to_tstring(e.what());
        StartupStore(_T("TerrainRendererMemory : %s"), error.c_str());
        OutOfMemory(_T(__FILE__), __LINE__);
        ToggleMultimapTerrain();

        return;
      }
    }

    screen_buffer->SetDirty();

    // The logic from Height() and ColorTable() has been moved inside Draw().
    // We still need to set the sun direction for shading.
    // The following calls are now handled inside trenderer->Draw()
    Height({rc.left, rc.top}, proj);
    ColorTable();

    if (DoShading()) {
      // calculate sunlight vector
      const double fudgeelevation = (10.0 + 80.0 * GetBrightness() / 255.0);

      const double cos_elevation = fastcosine(fudgeelevation);
      const double sin_elevation = fastsine(fudgeelevation);

      const double sin_azimuth = fastsine(sunazimuth);
      const double cos_azimuth = fastcosine(sunazimuth);

      const int sx = (255 * (cos_elevation * sin_azimuth));
      const int sy = (255 * (cos_elevation * cos_azimuth));
      const int sz = (255 * sin_elevation);

      Slope_shading(sx, sy, sz);
    }
    else {
      Slope();
    }

    FixOldMapWater();

    if (IsoLine_Config) {
      DrawIsoLine();
    }

#ifdef USE_TERRAIN_BLUR
    if (blursize > 0) {
      screen_buffer->Blur(blursize);
    }
#endif
  }

  SetDirty(false);
  screen_buffer->DrawStretch(Surface, rc);
}
