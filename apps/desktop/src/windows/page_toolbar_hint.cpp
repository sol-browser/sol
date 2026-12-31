#include "windows/page_corners.h"
#include "windows/toolbar_hint.h"
#include <d2d1effects.h>
#include <dwrite.h>

using Microsoft::WRL::ComPtr;
namespace red {
namespace {
D2D1_COLOR_F Color(Rgb c, float alpha = 1) {
  return D2D1::ColorF(c.r / 255.f, c.g / 255.f, c.b / 255.f, alpha);
}

// Draw the shadow separately so its blur can't soften the text or border.
bool PaintHint(ID2D1DeviceContext* dc, IDXGISurface* target, POINT offset, const HintBox& box,
               int inset, float scale, IDWriteTextLayout* label, const Theme& theme, bool dark) {
  ComPtr<ID2D1Bitmap1> bitmap;
  const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ComPtr<ID2D1SolidColorBrush> brush;
  ComPtr<ID2D1CommandList> shadow;
  ComPtr<ID2D1Effect> blur;
  if (FAILED(dc->CreateBitmapFromDxgiSurface(target, &props, &bitmap)) ||
      FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, .2f), &brush)) ||
      FAILED(dc->CreateCommandList(&shadow)) || FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &blur))) return false;

  const float edge = inset + .5f * scale;
  const auto card = D2D1::RoundedRect(D2D1::RectF(edge, edge, inset + box.width - .5f * scale,
      inset + box.height - .5f * scale), 4.5f * scale, 4.5f * scale);
  dc->SetTarget(shadow.Get());
  dc->SetTransform(D2D1::Matrix3x2F::Translation(0, 2 * scale));
  dc->BeginDraw();
  dc->FillRoundedRectangle(card, brush.Get());
  const auto drawn = dc->EndDraw();
  dc->SetTarget(nullptr);
  if (FAILED(drawn) || FAILED(shadow->Close()) ||
      FAILED(blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 4.f * scale))) return false;
  blur->SetInput(0, shadow.Get());

  dc->SetTarget(bitmap.Get());
  dc->BeginDraw();
  dc->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x), static_cast<float>(offset.y)));
  dc->PushAxisAlignedClip(D2D1::RectF(0, 0, static_cast<float>(box.width + 2 * inset),
      static_cast<float>(box.height + 2 * inset)), D2D1_ANTIALIAS_MODE_ALIASED);
  dc->Clear(D2D1::ColorF(0, 0, 0, 0));
  dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  dc->DrawImage(blur.Get());
  // Keep in sync with .sidebar-tooltip and the inherited foreground in style.css.
  brush->SetColor(Color(OklchToSrgb(dark ? .25 : .96, .012, theme.hue)));
  // Out to the box's edge, under the translucent border, as a CSS background: otherwise the page shows through it.
  const auto fill = D2D1::RoundedRect(D2D1::RectF(static_cast<float>(inset), static_cast<float>(inset),
      static_cast<float>(inset + box.width), static_cast<float>(inset + box.height)), 5 * scale, 5 * scale);
  dc->FillRoundedRectangle(fill, brush.Get());
  brush->SetColor(Color(OklchToSrgb(.65, .02, theme.hue), .25f));
  dc->DrawRoundedRectangle(card, brush.Get(), scale);
  brush->SetColor(Color(OklchToSrgb(dark ? .9232 : .2763, .0324, theme.hue - 2.0)));
  dc->DrawTextLayout(D2D1::Point2F(inset + 8 * scale, inset + 5 * scale), label, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  dc->PopAxisAlignedClip();
  const auto result = dc->EndDraw();
  dc->SetTarget(nullptr);
  return SUCCEEDED(result);
}
}  // namespace

bool PageCorners::ShowToolbarHint(HWND parent, const RECT& anchor, float scale, const std::wstring& text,
                                 bool information, const Theme& theme, bool dark, RECT& bounds) {
  RECT client{};
  if (!GetClientRect(parent, &client) || !Init(parent)) return false;
  const auto limits = HintLimits(client.right, client.bottom, information, scale);
  const float max_width = limits.width - 16 * scale;
  const float max_height = limits.height - 10 * scale;
  if (max_width < 11 * scale || max_height < 15 * scale) return false;

  ComPtr<IDWriteFactory> fonts;
  ComPtr<IDWriteTextFormat> format;
  ComPtr<IDWriteTextLayout> layout;
  ComPtr<IDWriteInlineObject> ellipsis;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
          reinterpret_cast<IUnknown**>(fonts.GetAddressOf()))) ||
      FAILED(fonts->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
          DWRITE_FONT_STRETCH_NORMAL, 11 * scale, L"en-US", &format)) ||
      FAILED(format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 14.85f * scale, 11 * scale))) return false;
  if (!information) {
    const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    if (FAILED(fonts->CreateEllipsisTrimmingSign(format.Get(), &ellipsis)) ||
        FAILED(format->SetTrimming(&trim, ellipsis.Get()))) return false;
  }
  DWRITE_TEXT_METRICS metrics{};
  if (FAILED(fonts->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(),
          max_width, max_height, &layout)) || FAILED(layout->GetMetrics(&metrics))) return false;
  const auto box = PlaceHint({anchor.left, anchor.top, anchor.right - anchor.left, anchor.bottom - anchor.top},
      client.right, client.bottom, limits.x,
      std::min(limits.width, static_cast<int>(std::ceil(metrics.width + 16 * scale))),
      static_cast<int>(std::ceil(metrics.height + 10 * scale)));
  if (!box.width || box.height > limits.height) return false;
  const int inset = std::lround(14 * scale);
  ComPtr<IDCompositionSurface> surface;
  if (FAILED(device_->CreateSurface(box.width + 2 * inset, box.height + 2 * inset, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    DXGI_ALPHA_MODE_PREMULTIPLIED, &surface))) return false;
  ComPtr<IDXGISurface> target;
  POINT offset{};
  if (FAILED(surface->BeginDraw(nullptr, __uuidof(IDXGISurface), &target, &offset))) return false;
  const bool ok = PaintHint(d2d_.Get(), target.Get(), offset, box, inset, scale, layout.Get(), theme, dark);
  if (FAILED(surface->EndDraw()) || !ok) return false;
  ComPtr<IDCompositionVisual> hint;
  if (FAILED(device_->CreateVisual(&hint)) || FAILED(hint->SetContent(surface.Get())) ||
      FAILED(hint->SetOffsetX(static_cast<float>(box.x - inset))) ||
      FAILED(hint->SetOffsetY(static_cast<float>(box.y - inset))) ||
      FAILED(root_->AddVisual(hint.Get(), FALSE, nullptr))) return false;
  toolbar_hint_ = hint;
  if (FAILED(device_->Commit())) { HideToolbarHint(); return false; }
  bounds = {box.x, box.y, box.x + box.width, box.y + box.height};
  return true;
}

void PageCorners::HideToolbarHint() {
  if (!toolbar_hint_) return;
  root_->RemoveVisual(toolbar_hint_.Get());
  toolbar_hint_.Reset();
  device_->Commit();
}
}  // namespace red
