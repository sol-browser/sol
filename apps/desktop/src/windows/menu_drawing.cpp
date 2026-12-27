#include "windows/menu_drawing.h"
#include "history/favicon_cache.h"
#include "include/cef_parser.h"
#include "windows/graphics_device.h"
#include "windows/menu_icons.h"
#include "windows/motion.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <shlwapi.h>
#include <cmath>

namespace red {
namespace {
using Microsoft::WRL::ComPtr;
constexpr float kPadding = 5, kRowHeight = 32;

D2D1_COLOR_F Color(Rgb rgb, float opacity = 1) {
  return D2D1::ColorF(rgb.r / 255.f, rgb.g / 255.f, rgb.b / 255.f, opacity);
}

ComPtr<IDWriteTextFormat> Format(IDWriteFactory* factory, float size, bool ellipsis,
                                 DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
  ComPtr<IDWriteFontCollection> fonts;
  UINT32 index = 0;
  BOOL exists = FALSE;
  if (SUCCEEDED(factory->GetSystemFontCollection(&fonts))) fonts->FindFamilyName(L"Segoe UI Variable", &index, &exists);
  ComPtr<IDWriteTextFormat> format;
  if (FAILED(factory->CreateTextFormat(exists ? L"Segoe UI Variable" : L"Segoe UI", nullptr, weight,
      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &format))) return nullptr;
  format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  if (ellipsis) {
    ComPtr<IDWriteInlineObject> sign;
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    if (SUCCEEDED(factory->CreateEllipsisTrimmingSign(format.Get(), &sign))) format->SetTrimming(&trimming, sign.Get());
  } else {
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
  }
  return format;
}
}  // namespace

bool MenuDrawing::Initialize() {
  if (device_) return true;
  const auto* graphics = SharedGraphicsDevice();
  if (!graphics || FAILED(graphics->d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_)) ||
      FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &write_))) return false;
  context_.As(&svg_context_);
  label_ = Format(write_.Get(), 13, true);
  shortcut_ = Format(write_.Get(), 11.5f, false);
  // Mode chips (command bar's Actions / site search): small semi-bold text centred in a pill.
  chip_ = Format(write_.Get(), 11.5f, true, DWRITE_FONT_WEIGHT_SEMI_BOLD);
  if (chip_) chip_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));
  return label_ && shortcut_ && SUCCEEDED(DCompositionCreateDevice(graphics->dxgi.Get(), IID_PPV_ARGS(&device_)));
}

void MenuDrawing::ConfigureWindow(HWND window) {
  const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_DONOTROUND;
  const DWMNCRENDERINGPOLICY rendering = DWMNCRP_DISABLED;
  const COLORREF border = DWMWA_COLOR_NONE;
  const BOOL on = TRUE;
  DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
  DwmSetWindowAttribute(window, DWMWA_NCRENDERING_POLICY, &rendering, sizeof(rendering));
  DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
  DwmSetWindowAttribute(window, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof(on));
}

bool MenuDrawing::Attach(Scene& scene, HWND window, bool animate_bands) {
  if (FAILED(device_->CreateTargetForHwnd(window, TRUE, &scene.target)) || FAILED(device_->CreateVisual(&scene.root)) ||
      FAILED(device_->CreateVisual(&scene.shadow)) || FAILED(device_->CreateVisual(&scene.card)) ||
      FAILED(device_->CreateEffectGroup(&scene.opacity)) || FAILED(device_->CreateScaleTransform(&scene.scale)) ||
      FAILED(scene.root->SetEffect(scene.opacity.Get())) || FAILED(scene.root->SetTransform(scene.scale.Get())) ||
      FAILED(scene.root->AddVisual(scene.shadow.Get(), FALSE, nullptr)) ||
      FAILED(scene.root->AddVisual(scene.card.Get(), TRUE, scene.shadow.Get())) ||
      FAILED(scene.target->SetRoot(scene.root.Get()))) return false;
  if (!animate_bands) return true;
  for (auto& band : scene.bands) {
    if (FAILED(device_->CreateVisual(&band.visual)) || FAILED(device_->CreateRectangleClip(&band.clip)) ||
        FAILED(device_->CreateEffectGroup(&band.opacity)) || FAILED(band.visual->SetClip(band.clip.Get())) ||
        FAILED(band.visual->SetEffect(band.opacity.Get())) || FAILED(scene.card->AddVisual(band.visual.Get(), FALSE, nullptr))) return false;
  }
  return true;
}

bool MenuDrawing::AttachChild(Scene& scene, HWND child) {
  ComPtr<IUnknown> surface;
  return SUCCEEDED(device_->CreateSurfaceFromHwnd(child, &surface)) && SUCCEEDED(device_->CreateVisual(&scene.child)) &&
      SUCCEEDED(scene.child->SetContent(surface.Get())) && SUCCEEDED(scene.card->AddVisual(scene.child.Get(), TRUE, nullptr));
}

void MenuDrawing::MoveChild(Scene& scene, int x, int y) {
  scene.child->SetOffsetX(static_cast<float>(x));
  scene.child->SetOffsetY(static_cast<float>(y));
}

bool MenuDrawing::PrepareCard(Scene& scene, SIZE size, int margin, float dpi) {
  if (scene.background && size.cx == scene.size.cx && size.cy == scene.size.cy && dpi == scene.dpi && margin == scene.margin)
    return true;
  scene.background.Reset();
  scene.size = size;
  scene.margin = margin;
  scene.dpi = dpi;
  return SUCCEEDED(device_->CreateSurface(size.cx, size.cy, DXGI_FORMAT_B8G8R8A8_UNORM,
      DXGI_ALPHA_MODE_PREMULTIPLIED, &scene.background)) && SUCCEEDED(scene.card->SetContent(scene.background.Get())) &&
      SUCCEEDED(scene.card->SetOffsetX(static_cast<float>(margin))) && SUCCEEDED(scene.card->SetOffsetY(static_cast<float>(margin))) &&
      PaintShadow(scene, dpi);
}

bool MenuDrawing::PaintCard(Scene& scene, Rgb color, D2D1_COLOR_F border,
                            const std::function<void(ID2D1SolidColorBrush*)>& content) {
  const float dip = 96.f / scene.dpi, width = scene.size.cx * dip, height = scene.size.cy * dip;
  return PaintSurface(scene.background.Get(), scene.dpi, [&](ID2D1SolidColorBrush* brush) {
    brush->SetColor(Color(color));
    context_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, width, height), 8, 8), brush);
    brush->SetColor(border);
    context_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dip / 2, dip / 2, width - dip / 2, height - dip / 2), 7.5f, 7.5f), brush, dip);
    if (content) content(brush);
  });
}

float MenuDrawing::Measure(std::wstring_view text, IDWriteTextFormat* font) {
  ComPtr<IDWriteTextLayout> layout;
  DWRITE_TEXT_METRICS metrics{};
  if (!text.empty() && SUCCEEDED(write_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), font, 4096, 40, &layout)))
    layout->GetMetrics(&metrics);
  return std::ceil(metrics.widthIncludingTrailingWhitespace);
}

MenuRowWidths MenuDrawing::Widths(const MenuRow& row, bool icons, float max_width) {
  return MeasureMenuRow(Measure(row.label, label_.Get()), Measure(row.shortcut, shortcut_.Get()), icons, row.submenu, max_width);
}

void MenuDrawing::Icon(std::string_view name, float x, float y, float size, D2D1_COLOR_F color) {
  if (name.empty() || !svg_context_) return;
  auto found = icons_.find(name);
  if (found == icons_.end()) {
    const auto asset = std::ranges::find(kMenuIcons, name, [](const auto& entry) { return entry.first; });
    if (asset == std::end(kMenuIcons)) return;
    const auto svg = asset->second;
    ComPtr<IStream> stream(SHCreateMemStream(reinterpret_cast<const BYTE*>(svg.data()), static_cast<UINT>(svg.size())));
    ComPtr<ID2D1SvgDocument> document;
    if (!stream || FAILED(svg_context_->CreateSvgDocument(stream.Get(), D2D1::SizeF(24, 24), &document))) return;
    found = icons_.emplace(asset->first, std::move(document)).first;
  }
  auto* document = found->second.Get();
  ComPtr<ID2D1SvgElement> root;
  ComPtr<ID2D1SvgPaint> stroke;
  document->GetRoot(&root);
  if (!root || FAILED(document->CreatePaint(D2D1_SVG_PAINT_TYPE_COLOR, &color, nullptr, &stroke)) ||
      FAILED(root->SetAttributeValue(L"stroke", stroke.Get()))) return;
  D2D1_MATRIX_3X2_F transform{};
  context_->GetTransform(&transform);
  context_->SetTransform(D2D1::Matrix3x2F::Scale(size / 24, size / 24) * D2D1::Matrix3x2F::Translation(x, y) * transform);
  svg_context_->DrawSvgDocument(document);
  context_->SetTransform(transform);
}

ID2D1Bitmap1* MenuDrawing::Image(const std::string& url, const FaviconCache* favicons) {
  if (!wic_ || url.empty()) return nullptr;
  if (const auto found = images_.find(url); found != images_.end()) return found->second.Get();
  std::optional<std::string> contents;
  constexpr std::string_view data = "data:image/png;base64,", local = "sol://ui";
  if (url.starts_with(data) && url.size() <= 200000) {
    const auto bytes = CefBase64Decode(url.substr(data.size()));
    if (bytes && bytes->GetSize()) {
      contents.emplace(bytes->GetSize(), '\0');
      bytes->GetData(contents->data(), contents->size(), 0);
    }
  } else if (favicons && url.starts_with(local)) {
    contents = favicons->PngForPath(std::string_view(url).substr(local.size()));
  }
  if (!contents || contents->size() > 256 * 1024) return nullptr;
  ComPtr<IStream> stream(SHCreateMemStream(reinterpret_cast<const BYTE*>(contents->data()), static_cast<UINT>(contents->size())));
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> converter;
  ComPtr<ID2D1Bitmap1> bitmap;
  UINT width = 0, height = 0;
  if (!stream || FAILED(wic_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || width > 512 || height > 512 ||
      FAILED(wic_->CreateFormatConverter(&converter)) || FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
          WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
      FAILED(context_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap))) return nullptr;
  if (images_.size() >= 32) images_.clear();
  return images_.emplace(url, std::move(bitmap)).first->second.Get();
}

bool MenuDrawing::PaintSurface(IDCompositionSurface* surface, float dpi, const std::function<void(ID2D1SolidColorBrush*)>& draw) {
  ComPtr<IDXGISurface> back;
  POINT offset{};
  if (FAILED(surface->BeginDraw(nullptr, IID_PPV_ARGS(&back), &offset))) return false;
  ComPtr<ID2D1Bitmap1> target;
  ComPtr<ID2D1SolidColorBrush> brush;
  const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
  bool ok = SUCCEEDED(context_->CreateBitmapFromDxgiSurface(back.Get(), &properties, &target)) &&
      SUCCEEDED(context_->CreateSolidColorBrush(D2D1::ColorF(0xffffff), &brush));
  if (ok) {
    const float dip = 96.f / dpi;
    context_->SetTarget(target.Get());
    context_->SetDpi(dpi, dpi);
    context_->SetTransform(D2D1::Matrix3x2F::Translation(offset.x * dip, offset.y * dip));
    context_->BeginDraw();
    context_->Clear(D2D1::ColorF(0, 0, 0, 0));
    draw(brush.Get());
    ok = SUCCEEDED(context_->EndDraw());
    context_->SetTarget(nullptr);
  }
  return SUCCEEDED(surface->EndDraw()) && ok;
}

bool MenuDrawing::PaintShadow(Scene& scene, float dpi) {
  const float scale = dpi / 96.f;
  const int margin = scene.margin, width = scene.size.cx + 2 * margin, height = scene.size.cy + 2 * margin;
  if (FAILED(device_->CreateSurface(width, height, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
      &scene.shadow_surface))) return false;
  ComPtr<IDXGISurface> back;
  POINT offset{};
  if (FAILED(scene.shadow_surface->BeginDraw(nullptr, IID_PPV_ARGS(&back), &offset))) return false;
  const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ComPtr<ID2D1Bitmap1> target;
  ComPtr<ID2D1SolidColorBrush> brush;
  ComPtr<ID2D1CommandList> shape;
  ComPtr<ID2D1Effect> blur;
  bool ok = SUCCEEDED(context_->CreateBitmapFromDxgiSurface(back.Get(), &properties, &target)) &&
      SUCCEEDED(context_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, .34f), &brush)) &&
      SUCCEEDED(context_->CreateCommandList(&shape)) && SUCCEEDED(context_->CreateEffect(CLSID_D2D1GaussianBlur, &blur));
  if (ok) {
    // Pixels throughout: the card's rounded shape, a little lower, blurred.
    context_->SetDpi(96, 96);
    context_->SetTarget(shape.Get());
    context_->SetTransform(D2D1::Matrix3x2F::Identity());
    context_->BeginDraw();
    const float x = static_cast<float>(margin), y = static_cast<float>(margin) + 4 * scale;
    context_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + scene.size.cx, y + scene.size.cy),
        8 * scale, 8 * scale), brush.Get());
    ok = SUCCEEDED(context_->EndDraw()) && SUCCEEDED(shape->Close());
    blur->SetInput(0, shape.Get());
    ok = SUCCEEDED(blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 7.f * scale)) && ok;
    context_->SetTarget(target.Get());
    context_->BeginDraw();
    context_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x), static_cast<float>(offset.y)));
    context_->PushAxisAlignedClip(D2D1::RectF(0, 0, static_cast<float>(width), static_cast<float>(height)), D2D1_ANTIALIAS_MODE_ALIASED);
    context_->Clear(D2D1::ColorF(0, 0, 0, 0));
    context_->DrawImage(blur.Get());
    context_->PopAxisAlignedClip();
    ok = SUCCEEDED(context_->EndDraw()) && ok;
    context_->SetTarget(nullptr);
  }
  return SUCCEEDED(scene.shadow_surface->EndDraw()) && ok && SUCCEEDED(scene.shadow->SetContent(scene.shadow_surface.Get()));
}

bool MenuDrawing::Paint(Scene& scene, SIZE size, int margin, float dpi, const Theme& theme, std::span<const MenuRow> rows,
                        std::span<const int> tops, int scroll, int selected, int expanded, bool keyboard, bool icons,
                        const FaviconCache* favicons) {
  const bool new_size = !scene.background || !scene.rows || size.cx != scene.size.cx || size.cy != scene.size.cy ||
      dpi != scene.dpi || margin != scene.margin;
  const float dip = 96.f / dpi, width = size.cx * dip, height = size.cy * dip;
  if (new_size) {
    scene.rows.Reset();
    if (!PrepareCard(scene, size, margin, dpi) || FAILED(device_->CreateSurface(size.cx, size.cy, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &scene.rows))) return false;
    for (const auto& band : scene.bands) if (FAILED(band.visual->SetContent(scene.rows.Get()))) return false;
  }
  const auto background = OklchToSrgb(.2607, std::min(.0193 * ThemeChromaScale(theme.intensity), .09), theme.hue - 3.7);
  const bool color_changed = background.r != scene.color.r || background.g != scene.color.g || background.b != scene.color.b;
  if (new_size || color_changed) {
    if (!PaintCard(scene, background, D2D1::ColorF(0xffffff, .10f))) return false;
    scene.color = background;
  }
  const std::array<size_t, 5> starts{0, 1, 3, 6, 9};
  const auto boundary = [&](size_t row) {
    return row < tops.size() ? std::clamp((tops[row] - scroll) / dip, 0.f, static_cast<float>(size.cy)) : static_cast<float>(size.cy);
  };
  for (size_t i = 0; i < scene.bands.size(); ++i) {
    const auto& clip = scene.bands[i].clip;
    clip->SetLeft(0.f);
    clip->SetRight(static_cast<float>(size.cx));
    clip->SetTop(i ? boundary(starts[i]) : 0.f);
    clip->SetBottom(i + 1 < starts.size() ? boundary(starts[i + 1]) : static_cast<float>(size.cy));
  }
  const auto accent = OklchToSrgb(.7907, std::min(.1267 * ThemeChromaScale(theme.intensity), .24), theme.hue - 5.7);
  const auto label_color = OklchToSrgb(.9334, 0, theme.hue - .3);
  const auto shortcut_color = OklchToSrgb(.7334, 0, theme.hue + .8);
  const bool painted = PaintSurface(scene.rows.Get(), dpi, [&](ID2D1SolidColorBrush* brush) {
    context_->PushAxisAlignedClip(D2D1::RectF(kPadding, kPadding, width - kPadding, height - kPadding), D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t index = 0; index < rows.size(); ++index) {
      const auto& row = rows[index];
      const float top = static_cast<float>(tops[index] - scroll);
      if (top + static_cast<float>(MenuRowHeight(row)) < kPadding || top > height - kPadding) continue;
      if (row.separator) {
        brush->SetColor(D2D1::ColorF(0xffffff, .09f));
        context_->FillRectangle(D2D1::RectF(11, top + 4, width - 11, top + 4 + dip), brush);
        continue;
      }
      const int row_index = static_cast<int>(index);
      const auto highlight = D2D1::RoundedRect(D2D1::RectF(5, top, width - 5, top + static_cast<float>(MenuRowHeight(row))), 7, 7);
      if (row_index == selected || row_index == expanded) {
        brush->SetColor(D2D1::ColorF(0xffffff, .09f));
        context_->FillRoundedRectangle(highlight, brush);
        if (keyboard && row_index == selected) {
          brush->SetColor(D2D1::ColorF(0xffffff, .15f));
          context_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(5.5f, top + .5f, width - 5.5f, highlight.rect.bottom - .5f), 7, 7), brush);
        }
      }
      const float opacity = row.enabled ? 1.f : .38f;
      float left = 15, right = width - 15;
      if (icons) {
        if (auto* bitmap = Image(row.image, favicons)) {
          const auto image_size = bitmap->GetSize();
          const float scale = 16 / std::max(image_size.width, image_size.height);
          const float half_x = image_size.width * scale / 2, half_y = image_size.height * scale / 2;
          context_->DrawBitmap(bitmap, D2D1::RectF(24 - half_x, top + 16 - half_y, 24 + half_x, top + 16 + half_y), opacity);
        } else {
          Icon(row.checked ? std::string_view("check") : row.icon, 16, top + 8, 16,
              Color(row.checked ? accent : label_color, opacity * .92f));
        }
        left += 28;
      }
      if (row.slider) {
        // Filled up to the thumb like the site controls' slider; a notch marks the usual level.
        const float from = MenuTrackLeft(icons), to = MenuTrackRight(width), y = top + 38;
        const float thumb = MenuSliderX(*row.slider, row.value, from, to);
        const float middle = MenuSliderX(*row.slider, (row.slider->minimum + row.slider->maximum) / 2, from, to);
        brush->SetColor(D2D1::ColorF(0xffffff, .16f));
        context_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(from, y - 2, to, y + 2), 2, 2), brush);
        context_->FillRectangle(D2D1::RectF(middle - .5f, y - 5, middle + .5f, y + 5), brush);
        brush->SetColor(Color(accent, opacity));
        context_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(from, y - 2, thumb, y + 2), 2, 2), brush);
        brush->SetColor(Color(label_color, opacity));
        context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumb, y), kMenuSliderThumb, kMenuSliderThumb), brush);
      }
      if (row.submenu) {
        Icon("chevron", right - 12, top + 8.5f, 15, Color(label_color, opacity * .7f));
        right -= 24;
      }
      if (!row.shortcut.empty()) {
        const float shortcut_width = Measure(row.shortcut, shortcut_.Get());
        brush->SetColor(Color(shortcut_color, opacity));
        context_->DrawText(row.shortcut.data(), static_cast<UINT32>(row.shortcut.size()), shortcut_.Get(),
            D2D1::RectF(std::max(left, right - shortcut_width - 1), top, right, top + kRowHeight), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        right -= shortcut_width + 28;
      }
      if (right > left + 8) {
        brush->SetColor(Color(label_color, opacity));
        context_->DrawText(row.label.data(), static_cast<UINT32>(row.label.size()), label_.Get(),
            D2D1::RectF(left, top, right - 8, top + kRowHeight), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
      }
    }
    context_->PopAxisAlignedClip();
  });
  return painted && SUCCEEDED(device_->Commit());
}

void MenuDrawing::Open(Scene& scene, bool animate, float origin_x, float origin_y) {
  scene.scale->SetCenterX(scene.margin + scene.size.cx * origin_x);
  scene.scale->SetCenterY(scene.margin + scene.size.cy * origin_y);
  // The card turns opaque well before it has grown: a slow fade showed the sidebar through the
  // menu for ~100 ms (menu_motion_experiment.py, 2026-12-04).
  const auto grow = animate ? EaseNativeMotion(device_.Get(), .96f, 1.f, .18f) : nullptr;
  const auto fade = animate ? EaseNativeMotion(device_.Get(), 0.f, 1.f, .09f) : nullptr;
  if (grow && fade) {
    scene.scale->SetScaleX(grow.Get());
    scene.scale->SetScaleY(grow.Get());
    scene.opacity->SetOpacity(fade.Get());
  } else {
    scene.scale->SetScaleX(1.f);
    scene.scale->SetScaleY(1.f);
    scene.opacity->SetOpacity(1.f);
  }
  for (size_t i = 0; i < scene.bands.size(); ++i) {
    auto& band = scene.bands[i];
    if (!band.visual) break;
    const float delay = static_cast<float>(i) * .012f;
    const auto slide = animate ? EaseNativeMotion(device_.Get(), -3.f * scene.dpi / 96, 0.f, .18f, delay) : nullptr;
    const auto reveal = animate ? EaseNativeMotion(device_.Get(), 0.f, 1.f, .12f, delay) : nullptr;
    if (slide && reveal) {
      band.visual->SetOffsetY(slide.Get());
      band.opacity->SetOpacity(reveal.Get());
    } else {
      band.visual->SetOffsetY(0.f);
      band.opacity->SetOpacity(1.f);
    }
  }
  device_->Commit();
}

bool MenuDrawing::Fade(Scene& scene) {
  const auto fade = EaseNativeMotion(device_.Get(), 1.f, 0.f, .11f);
  return fade && SUCCEEDED(scene.opacity->SetOpacity(fade.Get())) && SUCCEEDED(device_->Commit());
}
}  // namespace red
