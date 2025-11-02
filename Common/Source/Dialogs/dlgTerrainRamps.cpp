#include "dlgSelectItem.h"
#include "LKLanguage.h"
#include "MapDraw/Terrain/ColorRamps.h"
#include "Terrain/STScreenBuffer.h"
#include "ScreenGeometry.h"
#include "RGB.h"

namespace {

class dlgTerrainRamps : public dlgSelectItem {
 public:
  dlgTerrainRamps() {
    auto min_height = std::numeric_limits<int16_t>::max();
    auto max_height = std::numeric_limits<int16_t>::min();

    for (auto& ramp : TerrainColorRamps()) {
      min_height = std::min(min_height, ramp.colors.front().height);
      max_height = std::max(max_height, ramp.colors.back().height);
    }

    double scale = (max_height - min_height) / 256.0;

    screen_buffers.resize(TerrainColorRamps::size());
    
    for (short i = 0; i < TerrainColorRamps::size(); ++i) {
      auto& ramp = TerrainColorRamps::at(i);
      const height_color_t& tshadow = ramp.shadow;
      const height_color_t& thighlight = ramp.highlight;

      auto& buffer = screen_buffers[i];
      buffer = std::make_unique<CSTScreenBuffer>(256, 128);
      for (int h = 0; h < 256; h++) {
        const TerrainColor height_color =
            ColorRampLookup(h * scale + min_height, ramp);
        for (int mag = -64; mag < 64; mag++) {
          buffer->GetRow(mag + 64)[h] =
              BGRColor(TerrainShading(tshadow, thighlight, mag, height_color));
        }
      }
    }
  }

 protected:
  void DrawItem(LKSurface& Surface, const PixelRect& DrawRect,
                size_t ItemIndex) const override {
    auto& buffer = screen_buffers[ItemIndex];
    if (buffer) {
      buffer->DrawStretch(Surface, DrawRect);
    }

    const TCHAR* szText = TerrainColorRamps::at(ItemIndex).name();
    Surface.SetBackgroundTransparent();
    Surface.SetTextColor(RGB_BLACK);
    RECT rc = DrawRect;
    rc.left += DLGSCALE(2);
    Surface.DrawText(szText, &rc, DT_VCENTER | DT_LEFT);
  }

  int GetItemCount() const override {
    return static_cast<int>(screen_buffers.size());
  }

  const TCHAR* GetTitle() const override {
    return MsgToken<703>();
  }

  std::vector<std::unique_ptr<CSTScreenBuffer>> screen_buffers;
};

}  // namespace

void dlgTerrainRampsShowModal() {
  dlgTerrainRamps().DoModal();
}
