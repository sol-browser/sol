#pragma once
#include <windows.h>
#include <cstring>
#include <string>
#include <string_view>
namespace red {
inline HGLOBAL ClipboardMemory(const void* data, size_t bytes) {
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  auto* destination = memory ? GlobalLock(memory) : nullptr;
  if (!destination) { if (memory) GlobalFree(memory); return nullptr; }
  std::memcpy(destination, data, bytes); GlobalUnlock(memory);
  return memory;
}
// A formatted link for apps that take HTML, and |plain| for the rest. Same rules as CopyPlainText.
inline int CopyHtmlText(HWND owner, const std::string& html, const std::wstring& plain, size_t limit) {
  if (html.empty() || plain.empty() || html.size() > limit || plain.size() > limit) return 400;
  static const UINT format = RegisterClipboardFormatW(L"HTML Format");
  HGLOBAL rich = ClipboardMemory(html.c_str(), html.size() + 1), text = ClipboardMemory(plain.c_str(), (plain.size() + 1) * sizeof(wchar_t));
  const bool ready = format && rich && text, opened = ready && OpenClipboard(owner);
  if (opened) {
    // Windows owns each allocation it accepted.
    if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, text)) {
      text = nullptr;
      if (SetClipboardData(format, rich)) rich = nullptr;
    }
    CloseClipboard();
  }
  const int code = !ready ? 500 : !opened ? 409 : rich ? 500 : 0;
  if (rich) GlobalFree(rich);
  if (text) GlobalFree(text);
  return code;
}
// Native UI thread only. Call after an explicit user action in trusted UI.
inline int CopyPlainText(HWND owner, std::wstring_view text, size_t limit) {
  if (text.empty() || text.size() > limit) return 400;
  const auto bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
  if (!memory) return 500;
  auto* destination = GlobalLock(memory);
  if (!destination) { GlobalFree(memory); return 500; }
  std::memcpy(destination, text.data(), text.size() * sizeof(wchar_t)); GlobalUnlock(memory);
  if (!OpenClipboard(owner)) { GlobalFree(memory); return 409; }
  const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
  CloseClipboard();
  // After SetClipboardData succeeds Windows owns this allocation.
  if (!copied) GlobalFree(memory);
  return copied ? 0 : 500;
}
inline int CopyLinkText(HWND owner, std::wstring_view text) {
  return CopyPlainText(owner, text, 4096);
}
}  // namespace red
