#pragma once
#include "app/theme.h"
#include "windows/menu_model.h"
#include <windows.h>
#include <d2d1_3.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace red {
class FaviconCache;

struct MenuRow : MenuRowState {
  std::string id, key, icon, image;
  std::wstring label, shortcut;
  bool checked = false, submenu = false;
  std::vector<MenuRow> children;
  // A slider row: |label| and the value above a track. |slide| hears every value; true when it is final.
  std::optional<MenuSlider> slider;
  int value = 0;
  std::function<void(int, bool)> slide;
};
constexpr int kMenuRowHeight = 32, kMenuSeparatorHeight = 9, kMenuSliderHeight = 52;
inline int MenuRowHeight(const MenuRow& row) {
  return row.separator ? kMenuSeparatorHeight : row.slider ? kMenuSliderHeight : kMenuRowHeight;
}
// The track of a slider row in a menu |width| DIP wide.
inline float MenuTrackLeft(bool icons) { return icons ? 43.f : 15.f; }
inline float MenuTrackRight(float width) { return width - 15; }

class MenuDrawing {
 public:
  struct Scene {
    struct Band {
      Microsoft::WRL::ComPtr<IDCompositionVisual> visual;
      Microsoft::WRL::ComPtr<IDCompositionRectangleClip> clip;
      Microsoft::WRL::ComPtr<IDCompositionEffectGroup> opacity;
    };
    Microsoft::WRL::ComPtr<IDCompositionTarget> target;
    // root (scale + opacity) holds the shadow and the card: they open and close as one.
    Microsoft::WRL::ComPtr<IDCompositionVisual> root, shadow, card;
    Microsoft::WRL::ComPtr<IDCompositionVisual> child;
    Microsoft::WRL::ComPtr<IDCompositionSurface> shadow_surface, background, rows;
    Microsoft::WRL::ComPtr<IDCompositionEffectGroup> opacity;
    Microsoft::WRL::ComPtr<IDCompositionScaleTransform> scale;
    std::array<Band, 5> bands;
    SIZE size{};  // The card (physical pixels); the window adds |margin| on every side.
    int margin = 0;
    float dpi = 96;
    Rgb color;
  };

  bool Initialize();
  bool Attach(Scene& scene, HWND window, bool animate_bands = true);
  bool AttachChild(Scene& scene, HWND child);
  bool PrepareCard(Scene& scene, SIZE size, int margin, float dpi);
  void MoveChild(Scene& scene, int x, int y);
  bool PaintCard(Scene& scene, Rgb color, D2D1_COLOR_F border,
                 const std::function<void(ID2D1SolidColorBrush*)>& content = {});
  ID2D1DeviceContext* context() const { return context_.Get(); }
  IDWriteTextFormat* label_font() const { return label_.Get(); }
  IDWriteTextFormat* chip_font() const { return chip_.Get(); }
  bool Commit() { return SUCCEEDED(device_->Commit()); }
  static void ConfigureWindow(HWND window);
  float Measure(std::wstring_view text, IDWriteTextFormat* font);
  void Icon(std::string_view name, float x, float y, float size, D2D1_COLOR_F color);
  ID2D1Bitmap1* Image(const std::string& url, const FaviconCache* favicons);
  MenuRowWidths Widths(const MenuRow& row, bool icons, float max_width);
  // The menu's own shadow around the card (DIP): Windows' frame and shadow would not
  // take part in the opening and closing motion.
  static constexpr int kShadowMargin = 24;
  // |size|: the card in physical pixels; |margin|: the shadow area around it.
  bool Paint(Scene& scene, SIZE size, int margin, float dpi, const Theme& theme, std::span<const MenuRow> rows,
             std::span<const int> tops, int scroll, int selected, int expanded, bool keyboard, bool icons,
             const FaviconCache* favicons);
  void Open(Scene& scene, bool animate, float origin_x, float origin_y);
  bool Fade(Scene& scene);

 private:
  bool PaintSurface(IDCompositionSurface* surface, float dpi, const std::function<void(ID2D1SolidColorBrush*)>& draw);
  bool PaintShadow(Scene& scene, float dpi);

  Microsoft::WRL::ComPtr<IDCompositionDevice> device_;
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
  Microsoft::WRL::ComPtr<ID2D1DeviceContext5> svg_context_;
  Microsoft::WRL::ComPtr<IDWriteFactory> write_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> label_, shortcut_, chip_;
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
  std::map<std::string_view, Microsoft::WRL::ComPtr<ID2D1SvgDocument>, std::less<>> icons_;
  std::map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap1>, std::less<>> images_;
};
}  // namespace red
