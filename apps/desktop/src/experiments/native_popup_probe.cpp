#include "app/session.h"
#include "app/state.h"
#include "interface_strings.h"
#include "windows/motion.h"
#include "include/views/cef_window.h"
#include <commctrl.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <richedit.h>

namespace red {
namespace {
using Microsoft::WRL::ComPtr;
constexpr int kWidth = 450;
constexpr int kHeight = 132;
constexpr float kAnimationSeconds = .168f;
constexpr UINT_PTR kSettle = 1;
constexpr wchar_t kClass[] = L"SolNativePopupProbe";

struct Probe {
  std::weak_ptr<State> state;
  HWND owner = nullptr;
  HWND page = nullptr;
  HWND window = nullptr;
  HWND edit = nullptr;
  UINT dpi = 96;
  ComPtr<IDCompositionDevice> device;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> card;
  ComPtr<IDCompositionVisual> edit_picture;
  bool cloaked = false;
  bool focused_at_show = false;

  int Pixels(int dip) const { return MulDiv(dip, static_cast<int>(dpi), 96); }
  void Record(const char* event, CefRefPtr<CefDictionaryValue> data = nullptr) const {
    if (const auto current = state.lock()) current->Record(event, data);
  }
};

HRESULT DrawCard(Probe& probe, IDXGIDevice* dxgi, std::wstring_view label, const Theme& theme) {
  ComPtr<ID2D1Factory1> factory;
  ComPtr<ID2D1Device> device;
  ComPtr<ID2D1DeviceContext> context;
  ComPtr<IDWriteFactory> write;
  ComPtr<IDWriteTextFormat> font;
  ComPtr<IDCompositionSurface> surface;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
      FAILED(factory->CreateDevice(dxgi, &device)) ||
      FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context)) ||
      FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &write)) ||
      FAILED(write->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
          DWRITE_FONT_STRETCH_NORMAL, 14.f, L"", &font)) ||
      FAILED(probe.device->CreateSurface(probe.Pixels(kWidth), probe.Pixels(kHeight), DXGI_FORMAT_B8G8R8A8_UNORM,
          DXGI_ALPHA_MODE_PREMULTIPLIED, &surface))) return E_FAIL;
  ComPtr<IDXGISurface> bitmap;
  POINT offset{};
  HRESULT status = surface->BeginDraw(nullptr, IID_PPV_ARGS(&bitmap), &offset);
  if (FAILED(status)) return status;
  ComPtr<ID2D1Bitmap1> destination;
  const float dpi = static_cast<float>(probe.dpi);
  const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
  ComPtr<ID2D1SolidColorBrush> brush;
  status = context->CreateBitmapFromDxgiSurface(bitmap.Get(), &props, &destination);
  if (SUCCEEDED(status)) status = context->CreateSolidColorBrush(D2D1::ColorF(0x101012), &brush);
  if (SUCCEEDED(status)) {
    const auto tint = Themed({176, 122, 196}, theme, false);
    context->SetTarget(destination.Get());
    context->SetDpi(dpi, dpi);
    context->SetTransform(D2D1::Matrix3x2F::Translation(offset.x * 96.f / dpi, offset.y * 96.f / dpi));
    context->BeginDraw();
    context->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
    context->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, kWidth, kHeight), 8, 8), brush.Get());
    brush->SetColor(D2D1::ColorF(tint.r / 255.f, tint.g / 255.f, tint.b / 255.f));
    context->DrawLine(D2D1::Point2F(12, 55), D2D1::Point2F(kWidth - 12, 55), brush.Get());
    context->DrawText(label.data(), static_cast<UINT32>(label.size()), font.Get(),
        D2D1::RectF(15, 73, kWidth - 15, kHeight - 12), brush.Get());
    status = context->EndDraw();
    context->SetTarget(nullptr);
  }
  const HRESULT ended = surface->EndDraw();
  if (FAILED(status)) return status;
  return FAILED(ended) ? ended : probe.card->SetContent(surface.Get());
}

HRESULT Compose(Probe& probe, std::wstring_view label, const Theme& theme, bool animate) {
  ComPtr<ID3D11Device> graphics;
  const auto create = [&graphics](D3D_DRIVER_TYPE driver) {
    return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
        D3D11_SDK_VERSION, &graphics, nullptr, nullptr);
  };
  ComPtr<IDXGIDevice> dxgi;
  if ((FAILED(create(D3D_DRIVER_TYPE_HARDWARE)) && FAILED(create(D3D_DRIVER_TYPE_WARP))) ||
      FAILED(graphics.As(&dxgi)) || FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&probe.device))) ||
      FAILED(probe.device->CreateTargetForHwnd(probe.window, FALSE, &probe.target)) ||
      FAILED(probe.device->CreateVisual(&probe.card)) || FAILED(probe.target->SetRoot(probe.card.Get()))) return E_FAIL;
  const HRESULT drawn = DrawCard(probe, dxgi.Get(), label, theme);
  if (FAILED(drawn)) return drawn;
  if (!animate) return probe.device->Commit();

  ComPtr<IDCompositionScaleTransform> scale;
  ComPtr<IDCompositionEffectGroup> opacity;
  ComPtr<IUnknown> edit_surface;
  const auto grow = EaseNativeMotion(probe.device.Get(), .96f, 1.f, kAnimationSeconds);
  const auto fade = EaseNativeMotion(probe.device.Get(), .08f, 1.f, kAnimationSeconds);
  if (!grow || !fade || FAILED(probe.device->CreateScaleTransform(&scale)) ||
      FAILED(probe.device->CreateEffectGroup(&opacity)) || FAILED(probe.device->CreateVisual(&probe.edit_picture)) ||
      FAILED(probe.device->CreateSurfaceFromHwnd(probe.edit, &edit_surface)) ||
      FAILED(probe.edit_picture->SetContent(edit_surface.Get())) ||
      FAILED(probe.edit_picture->SetOffsetX(static_cast<float>(probe.Pixels(14)))) ||
      FAILED(probe.edit_picture->SetOffsetY(static_cast<float>(probe.Pixels(16)))) ||
      FAILED(probe.card->AddVisual(probe.edit_picture.Get(), FALSE, nullptr)) ||
      FAILED(scale->SetCenterX(probe.Pixels(kWidth) * .5f)) || FAILED(scale->SetScaleX(grow.Get())) ||
      FAILED(scale->SetScaleY(grow.Get())) || FAILED(opacity->SetOpacity(fade.Get())) ||
      FAILED(probe.card->SetTransform(scale.Get())) || FAILED(probe.card->SetEffect(opacity.Get()))) return E_FAIL;
  const BOOL cloak = TRUE;
  const HRESULT cloaked = DwmSetWindowAttribute(probe.edit, DWMWA_CLOAK, &cloak, sizeof(cloak));
  if (FAILED(cloaked)) return cloaked;
  probe.cloaked = true;
  return probe.device->Commit();
}

LRESULT CALLBACK EditProc(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR context) {
  auto& probe = *reinterpret_cast<Probe*>(context);
  if (message == WM_KEYDOWN && w == VK_ESCAPE) {
    PostMessageW(probe.window, WM_CLOSE, 0, 0);
    return 0;
  }
  return DefSubclassProc(window, message, w, l);
}

LRESULT CALLBACK PopupProc(HWND window, UINT message, WPARAM w, LPARAM l) {
  auto* probe = reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_TIMER && w == kSettle && probe) {
    KillTimer(window, kSettle);
    HRESULT uncloaked = S_OK;
    if (probe->cloaked) {
      const BOOL cloak = FALSE;
      uncloaked = DwmSetWindowAttribute(probe->edit, DWMWA_CLOAK, &cloak, sizeof(cloak));
      probe->card->RemoveVisual(probe->edit_picture.Get());
      probe->device->Commit();
      probe->cloaked = false;
    }
    if (GetForegroundWindow() == window) SetFocus(probe->edit);
    auto data = CefDictionaryValue::Create();
    data->SetBool("focused", GetFocus() == probe->edit);
    data->SetBool("focused_at_show", probe->focused_at_show);
    data->SetBool("edit_uncloaked", SUCCEEDED(uncloaked));
    const auto z = GetWindow(window, GW_OWNER);
    data->SetBool("owned", z == probe->owner);
    RECT rect{};
    GetWindowRect(window, &rect);
    const POINT point{rect.left + (rect.right - rect.left) / 2, rect.bottom - 12};
    RECT page_bounds{};
    data->SetBool("above_page", IsChild(probe->owner, probe->page) && GetWindowRect(probe->page, &page_bounds) &&
        PtInRect(&page_bounds, point) && GetAncestor(WindowFromPoint(point), GA_ROOT) == window);
    probe->Record("native_popup_probe_settled", data);
    return 0;
  }
  if (message == WM_NOTIFY && probe) {
    const auto* details = reinterpret_cast<const NMHDR*>(l);
    if (details->hwndFrom == probe->edit && details->code == EN_STARTCOMPOSITION) probe->Record("native_popup_probe_ime_started");
    if (details->hwndFrom == probe->edit && details->code == EN_ENDCOMPOSITION) probe->Record("native_popup_probe_ime_ended");
  }
  if (message == WM_NCDESTROY && probe) {
    SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    delete probe;
  }
  return DefWindowProcW(window, message, w, l);
}
}  // namespace

void RunNativePopupProbe(const std::shared_ptr<State>& state) {
  const auto instance = GetModuleHandleW(nullptr);
  WNDCLASSW wc{};
  wc.hInstance = instance;
  wc.lpfnWndProc = PopupProc;
  wc.lpszClassName = kClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  static const HMODULE rich_edit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!rich_edit || !RegisterClassW(&wc)) {
    state->Record("native_popup_probe_initialization_failed");
    return;
  }
  const auto owner = state->window->GetWindowHandle();
  const auto page = state->content->GetHost()->GetWindowHandle();
  RECT rect{};
  if (!GetWindowRect(page, &rect)) return;
  auto probe = std::make_unique<Probe>();
  probe->state = state;
  probe->owner = owner;
  probe->page = page;
  probe->dpi = GetDpiForWindow(owner);
  const int width = probe->Pixels(kWidth), height = probe->Pixels(kHeight);
  const auto locale = state->session ? state->session->interface_locale : "en";
  const auto title = CefString(InterfaceText(locale, InterfaceMessage::MenuNewTab)).ToWString();
  const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, title.c_str(),
      WS_POPUP | WS_CLIPCHILDREN, (rect.left + rect.right - width) / 2, rect.top + probe->Pixels(88),
      width, height, owner, nullptr, instance, nullptr);
  if (!window) { state->Record("native_popup_probe_window_failed"); return; }
  probe->window = window;
  const auto corners = DWMWCP_ROUND;
  const BOOL dark = TRUE;
  const HRESULT rounded = DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
  const HRESULT dark_mode = DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  // Isolate the measured animation from the system's window transitions.
  const HRESULT transitions = DwmSetWindowAttribute(window, DWMWA_TRANSITIONS_FORCEDISABLED, &dark, sizeof(dark));
  const auto edit = CreateWindowExW(WS_EX_LAYERED, MSFTEDIT_CLASS, nullptr, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
      probe->Pixels(14), probe->Pixels(16), width - probe->Pixels(28), probe->Pixels(28), window, nullptr, instance, nullptr);
  if (!edit) { DestroyWindow(window); state->Record("native_popup_probe_edit_failed"); return; }
  probe->edit = edit;
  SetLayeredWindowAttributes(edit, 0, 255, LWA_ALPHA);
  SendMessageW(edit, EM_EXLIMITTEXT, 0, 4096);
  SendMessageW(edit, EM_SETBKGNDCOLOR, FALSE, RGB(16, 16, 18));
  CHARFORMATW format{};
  format.cbSize = sizeof(format);
  format.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE;
  format.crTextColor = RGB(246, 243, 246);
  format.yHeight = 210;
  wcscpy_s(format.szFaceName, L"Segoe UI");
  SendMessageW(edit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
  SendMessageW(edit, EM_SETEVENTMASK, 0, ENM_STARTCOMPOSITION | ENM_ENDCOMPOSITION);
  SetWindowTextW(edit, title.c_str());
  SendMessageW(edit, EM_SETSEL, 0, -1);
  SetWindowSubclass(edit, EditProc, 1, reinterpret_cast<DWORD_PTR>(probe.get()));
  const bool animate = NativeMotionEnabled();
  const HRESULT composed = Compose(*probe, title, state->theme, animate);
  auto details = CefDictionaryValue::Create();
  details->SetInt("dpi", static_cast<int>(probe->dpi));
  details->SetInt("corner_hresult", rounded);
  details->SetInt("dark_hresult", dark_mode);
  details->SetInt("disable_transitions_hresult", transitions);
  details->SetInt("composition_hresult", composed);
  details->SetBool("animated", animate);
  details->SetString("hwnd", std::to_string(reinterpret_cast<uintptr_t>(window)));
  details->SetString("edit_hwnd", std::to_string(reinterpret_cast<uintptr_t>(edit)));
  state->Record("native_popup_probe_opening", details);
  if (FAILED(composed)) { DestroyWindow(window); return; }
  auto* live = probe.release();
  SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(live));
  ShowWindow(window, SW_SHOW);
  if (GetForegroundWindow() == window) SetFocus(edit);
  live->focused_at_show = GetFocus() == edit;
  SetTimer(window, kSettle, animate ? static_cast<UINT>(1000 * kAnimationSeconds) + 17 : 1, nullptr);
}
}  // namespace red
