#include "windows/shell_image.h"
#include <windows.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cwctype>

namespace red {
namespace {
using Microsoft::WRL::ComPtr;

ComPtr<IWICImagingFactory> Wic() {
  ComPtr<IWICImagingFactory> wic;
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
  return wic;
}

// |source| as PNG, scaled down (never up) to fit |size| on its longer side.
std::string EncodePng(IWICImagingFactory* wic, IWICBitmapSource* source, int size) {
  UINT width = 0, height = 0;
  if (!wic || !source || FAILED(source->GetSize(&width, &height)) || !width || !height) return {};
  ComPtr<IWICBitmapSource> image = source;
  if (size > 0 && (width > static_cast<UINT>(size) || height > static_cast<UINT>(size))) {
    const double scale = static_cast<double>(size) / std::max(width, height);
    ComPtr<IWICBitmapScaler> scaler;
    const UINT w = std::max<UINT>(1, static_cast<UINT>(width * scale + .5)), h = std::max<UINT>(1, static_cast<UINT>(height * scale + .5));
    if (FAILED(wic->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(source, w, h, WICBitmapInterpolationModeHighQualityCubic))) return {};
    image = scaler;
  }
  ComPtr<IWICFormatConverter> converter;
  if (FAILED(wic->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(image.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
  ComPtr<IStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
      FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
      FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
      FAILED(frame->WriteSource(converter.Get(), nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};
  std::string png;
  STATSTG stat{};
  HGLOBAL memory = nullptr;
  if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && SUCCEEDED(GetHGlobalFromStream(stream.Get(), &memory)) && stat.cbSize.QuadPart < (4 << 20)) {
    if (const void* bytes = GlobalLock(memory)) {
      png.assign(static_cast<const char*>(bytes), static_cast<size_t>(stat.cbSize.QuadPart));
      GlobalUnlock(memory);
    }
  }
  return png;
}

// Shell bitmaps are 32-bit with premultiplied alpha, except that many
// previews (a JPEG's) leave the alpha bytes at zero: read those as opaque.
bool HasAlpha(HBITMAP bitmap) {
  DIBSECTION dib{};
  if (GetObjectW(bitmap, sizeof(dib), &dib) != sizeof(dib) || dib.dsBm.bmBitsPixel != 32 || !dib.dsBm.bmBits) return true;
  const auto* bytes = static_cast<const BYTE*>(dib.dsBm.bmBits);
  const size_t pixels = static_cast<size_t>(dib.dsBm.bmWidth) * std::abs(dib.dsBm.bmHeight);
  for (size_t i = 0; i < pixels; ++i) if (bytes[i * 4 + 3]) return true;
  return false;
}

std::string BitmapPng(HBITMAP bitmap, int size) {
  const auto wic = Wic();
  ComPtr<IWICBitmap> source;
  if (!wic || FAILED(wic->CreateBitmapFromHBITMAP(bitmap, nullptr, HasAlpha(bitmap) ? WICBitmapUsePremultipliedAlpha : WICBitmapIgnoreAlpha, &source))) return {};
  return EncodePng(wic.Get(), source.Get(), size);
}

std::string ImagePng(IShellItem* item, int size, SIIGBF flags) {
  ComPtr<IShellItemImageFactory> factory;
  if (!item || size <= 0 || FAILED(item->QueryInterface(IID_PPV_ARGS(&factory)))) return {};
  HBITMAP bitmap = nullptr;
  if (FAILED(factory->GetImage(SIZE{size, size}, flags, &bitmap)) || !bitmap) return {};
  auto png = BitmapPng(bitmap, size);
  DeleteObject(bitmap);
  return png;
}
}  // namespace

std::string ShellItemIconPng(IShellItem* item, int size) {
  return ImagePng(item, size, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK);
}

std::string FileImagePng(const std::filesystem::path& path, int size, bool preview) {
  ComPtr<IShellItem> item;
  if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))) return {};
  // A preview is only an existing one or one Windows can make, never a type icon in a frame.
  if (preview) return ImagePng(item.Get(), size, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK);
  return ShellItemIconPng(item.Get(), size);
}

std::string FileTypeIconPng(const std::wstring& name, int size) {
  SHFILEINFOW info{};
  if (name.empty() || size <= 0 ||
      !SHGetFileInfoW(name.c_str(), FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) return {};
  // The 48 px list for anything larger than the classic 32 px icons; the jumbo
  // list pads types without a 256 px icon with empty space.
  ComPtr<IImageList> list;
  if (FAILED(SHGetImageList(size > 32 ? SHIL_EXTRALARGE : SHIL_LARGE, IID_PPV_ARGS(&list)))) return {};
  HICON icon = nullptr;
  if (FAILED(list->GetIcon(info.iIcon, ILD_TRANSPARENT, &icon)) || !icon) return {};
  std::string png;
  const auto wic = Wic();
  ComPtr<IWICBitmap> source;
  if (wic && SUCCEEDED(wic->CreateBitmapFromHICON(icon, &source))) png = EncodePng(wic.Get(), source.Get(), size);
  DestroyIcon(icon);
  return png;
}

bool HasFilePreview(const std::filesystem::path& name) {
  static constexpr std::array<std::wstring_view, 22> kPreviewed{
      L".png", L".jpg", L".jpeg", L".jfif", L".gif", L".webp", L".bmp", L".tif", L".tiff", L".heic", L".heif", L".avif",
      L".mp4", L".m4v", L".mov", L".mkv", L".webm", L".avi", L".wmv", L".pdf", L".ico", L".jxr"};
  std::wstring extension = name.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return std::find(kPreviewed.begin(), kPreviewed.end(), extension) != kPreviewed.end();
}
}  // namespace red
