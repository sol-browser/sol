#include "app/ui_resources.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "app/browsing_profiles.h"
#include "app/session.h"
#include "app/state.h"
#include "app/theme.h"
#include "app/windows_locale.h"
#include "downloads/download_icons.h"
#include "easels/easel_commands.h"
#include "easels/easel_live.h"
#include "history/favicon_cache.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_stream_resource_handler.h"
#include "trust_policy.h"
#include "windows/capture_window.h"
#include "windows/welcome_music.h"

namespace red::main_detail {
namespace {
namespace fs = std::filesystem;

// Resolve only an immutable in-memory asset map. Request paths never become
// filesystem paths. The browser identity check also covers subresource requests.
// Serves one cached favicon; keeps its bytes alive for the stream's lifetime.
class FaviconResource final : public CefStreamResourceHandler {
 public:
  FaviconResource(std::shared_ptr<std::string> bytes, CefRefPtr<CefStreamReader> stream, const CefResponse::HeaderMap& headers)
      : CefStreamResourceHandler(200, "OK", "image/png", headers, stream), bytes_(std::move(bytes)) {}
 private:
  std::shared_ptr<std::string> bytes_;
};
class ThemeResource final : public CefStreamResourceHandler {
 public:
  ThemeResource(std::shared_ptr<const std::string> body, CefRefPtr<CefStreamReader> stream, const CefResponse::HeaderMap& headers,
                const std::string& mime = "text/css")
      : CefStreamResourceHandler(200, "OK", mime, headers, stream), body_(std::move(body)) {}
 private:
  std::shared_ptr<const std::string> body_;  // Owns the bytes the stream reads.
};
// The Easel list and one document per board (trust_policy.h has the exact addresses).
bool IsEaselPath(const std::string& path) {
  const auto url = "sol://ui" + path;
  return url == kEaselsUrl || !EaselIdFromUrl(url).empty();
}
class UiResources final : public CefSchemeHandlerFactory {
 public:
  UiResources(std::shared_ptr<State> state, const fs::path& directory)
      : state_(state), interface_locale_(state->session ? state->session->interface_locale :
          red::ResolveInterfaceLanguage("system", red::SystemInterfaceLocale(state->probe ?
              CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-interface-language").ToString() : ""))) {
    // Only the list of files here: each is read on its first request and kept. Reading every
    // file at start held whatever the folder had, and a development install had kept hundreds
    // of old hashed bundles: ~435 MB in this process (docs/memory.md, 2026-12-05).
    std::error_code error;
    fs::recursive_directory_iterator iterator(directory, error), end;
    for (; !error && iterator != end; iterator.increment(error)) {
      const auto& item = *iterator;
      if (!item.is_regular_file(error) || item.is_symlink(error)) continue;
      auto extension = item.path().extension().string();
      std::string mime = extension == ".html" ? "text/html" :
                         extension == ".js" ? "text/javascript" :
                         extension == ".css" ? "text/css" : "";
      if (mime.empty()) continue;
      assets_["/" + item.path().lexically_relative(directory).generic_string()] = {mime, item.path(), nullptr};
    }
  }
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame, const CefString&, CefRefPtr<CefRequest> request) override {
    // A UI browser created before the session (the first-run welcome) is matched against this window.
    const auto owner = browser && state_->session ? state_->session->UiOwner(browser->GetIdentifier()) : nullptr;
    const auto state = owner ? owner : state_;
    if (!browser || (browser->GetIdentifier() != state->shell_id.load() && browser->GetIdentifier() != state->welcome_id.load() &&
                     browser->GetIdentifier() != state->panel_id.load() && browser->GetIdentifier() != state->integration_panel_id.load() &&
                     browser->GetIdentifier() != state->peek_id.load() &&
                     browser->GetIdentifier() != state->settings_id.load() && browser->GetIdentifier() != state->boost_id.load() && browser->GetIdentifier() != state->update_id.load() && browser->GetIdentifier() != state->capture_id.load() &&
                     !state->internal_pages.contains(browser->GetIdentifier()) &&
                     !state->IsDevToolsWindowUi(browser->GetIdentifier())) || !frame ||
        request->GetMethod() != "GET") return nullptr;
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts) || CefString(&parts.host) != "ui" ||
        parts.username.length || parts.password.length || parts.port.length ||
        parts.query.length || parts.fragment.length) return nullptr;
    auto path = CefString(&parts.path).ToString();
    if (path == "/theme.css") {
      // The current theme as CSS variables, linked before the UI's own styles
      // so the very first frame is themed (scripts apply it only later).
      const auto packed = state->theme_packed.load();
      const int hue = packed & 511, intensity = packed >> 9 & 255, noise = packed >> 17 & 127;
      const bool dark = packed >> 24 & 1;
      char css[200];
      std::snprintf(css, sizeof(css), ":root{--theme-hue:%d;--theme-chroma:%.2f;--theme-dark:%d;--theme-noise:%.2f;--theme-vivid:%.2f;%s}",
                    hue, red::ThemeChromaScale(intensity), dark ? 1 : 0, noise / 100.0, std::max(0, intensity - 100) / double(red::kThemeMaxIntensity - 100), dark ? "color-scheme:dark" : "");
      auto body = std::make_shared<std::string>(css);
      if (const auto palette=state->theme_palette_css.load()) *body += ":root{"+*palette+"}";
      // The document kind is stamped into HTML before parsing. Unlike :has(),
      // these backgrounds apply before React mounts or its first snapshot.
      *body += ":root[data-ui=panel],:root[data-ui=panel] body{background:#24252b;color-scheme:dark}"
               ":root[data-ui=command],:root[data-ui=command] body{background:#101012;color-scheme:dark}"
               ":root[data-ui=settings],:root[data-ui=settings] body{background:#1c1a20;color-scheme:dark}"
               ":root[data-ui=page],:root[data-ui=page] body{background:oklch(.2334 0 0);color-scheme:dark}"
               ":root[data-ui=menu],:root[data-ui=menu] body{background:#24252b;color-scheme:dark}";
      CefResponse::HeaderMap headers;
      headers.emplace("X-Content-Type-Options", "nosniff");
      headers.emplace("Cache-Control", "no-store");
      return new ThemeResource(body, CefStreamReader::CreateForData(body->data(), body->size()), headers);
    }
    if (path.starts_with("/favicon/")) {
      // Versions are immutable within this cache and reset on the next run.
      auto png = !state->private_window && state->session && state->session->profiles ? state->session->profiles->FaviconPng(path) :
          state->favicons ? state->favicons->PngForPath(path) : std::nullopt;
      if (!png) return nullptr;
      auto bytes = std::make_shared<std::string>(std::move(*png));
      auto stream = CefStreamReader::CreateForData(bytes->data(), bytes->size());
      CefResponse::HeaderMap headers;
      headers.emplace("X-Content-Type-Options", "nosniff");
      headers.emplace("Cache-Control", "no-store");
      return new FaviconResource(bytes, stream, headers);
    }
    if (path.starts_with("/download-icon/")) {
      // File pictures for the documents that list downloads: the shell
      // (Library), the Downloads popover and the downloads page tab.
      const int id = browser->GetIdentifier();
      if (id != state->shell_id.load() && id != state->panel_id.load() && !state->internal_pages.contains(id)) return nullptr;
      return red::CreateDownloadIconResource(state, browser, path);
    }
    if (path.starts_with("/capture-frame-") || path.starts_with("/capture-view-")) {
      // The still picture of the page for the capture window's own document only.
      const auto picture = red::CaptureFrame(browser->GetIdentifier(), path);
      if (!picture) return nullptr;
      auto body = std::make_shared<std::string>(*picture);
      CefResponse::HeaderMap headers;
      headers.emplace("X-Content-Type-Options", "nosniff");
      headers.emplace("Cache-Control", "no-store");
      return new ThemeResource(body, CefStreamReader::CreateForData(body->data(), body->size()), headers, "image/png");
    }
    if (path.starts_with("/easel-picture/")) {
      // A board's own pictures, for the Easel pages only (all are internal tabs).
      if (!state->internal_pages.contains(browser->GetIdentifier())) return nullptr;
      auto picture = red::EaselPictureForPath(*state, path);
      if (!picture) return nullptr;
      auto body = std::make_shared<std::string>(std::move(picture->bytes));
      CefResponse::HeaderMap headers;
      headers.emplace("X-Content-Type-Options", "nosniff");
      headers.emplace("Cache-Control", "no-store");
      return new ThemeResource(body, CefStreamReader::CreateForData(body->data(), body->size()), headers, picture->mime);
    }
    if (path.starts_with("/easel-frame/")) {
      // Frames of a board's own live cards.
      const auto body = state->internal_pages.contains(browser->GetIdentifier()) ? red::EaselLiveFrame(browser->GetIdentifier(), path) : nullptr;
      if (!body) return nullptr;
      CefResponse::HeaderMap headers;
      headers.emplace("X-Content-Type-Options", "nosniff");
      headers.emplace("Cache-Control", "no-store");
      return new ThemeResource(body, CefStreamReader::CreateForData(const_cast<char*>(body->data()), body->size()), headers, "application/octet-stream");
    }
    if (path == "/welcome-music.mp3") {
      // The welcome's track, for the welcome to read its rhythm (Windows plays it).
      const auto track = red::WelcomeMusic::Track();
      auto stream = track.empty() ? nullptr : CefStreamReader::CreateForFile(track.wstring());
      if (!stream) return nullptr;
      CefResponse::HeaderMap headers;
      headers.emplace("X-Content-Type-Options", "nosniff");
      headers.emplace("Cache-Control", "no-store");
      return new CefStreamResourceHandler(200, "OK", "audio/mpeg", headers, stream);
    }
    auto found = assets_.find(path == "/welcome.html" || path == "/panel.html" || path == "/peek.html" || path == "/settings.html" || path == "/boost.html" || path == "/update.html" || path == "/capture.html" || path == "/history.html" || path == "/downloads.html" || path == "/devtools.html" || IsEaselPath(path) ? "/index.html" : path);
    if (found == assets_.end()) return nullptr;
    auto& asset = found->second;
    const auto bytes = Body(asset);
    if (!bytes) return nullptr;
    CefResponse::HeaderMap headers;
    const bool theme_host = path == "/index.html" || path == "/panel.html" || path == "/peek.html" || path == "/welcome.html";
    headers.emplace("Content-Security-Policy", std::string("default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:") +
        (theme_host ? " blob:" : "") + "; connect-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'");
    headers.emplace("X-Content-Type-Options", "nosniff");
    headers.emplace("Cache-Control", "no-store");
    if (asset.mime == "text/html") {
      auto body = std::make_shared<std::string>(*bytes);
      constexpr std::string_view default_tag = "<html lang=\"en\"";
      if (const auto html = body->find(default_tag); html != std::string::npos) {
        body->replace(html, default_tag.size(), "<html lang=\"" + interface_locale_ + "\"");
        const auto surface = path == "/panel.html" ? "panel" : path == "/welcome.html" ? "welcome" :
            path == "/settings.html" ? "settings" : path == "/boost.html" ? "boost" :
            path == "/update.html" ? "update" : path == "/capture.html" ? "capture" :
path == "/history.html" || path == "/downloads.html" || IsEaselPath(path) ? "page" : nullptr;
        if (surface) body->insert(html + 5, std::string(" data-ui=\"") + surface + "\"");
      }
      return new ThemeResource(body, CefStreamReader::CreateForData(body->data(), body->size()), headers, "text/html");
    }
    return new ThemeResource(bytes, CefStreamReader::CreateForData(const_cast<char*>(bytes->data()), bytes->size()),
                             headers, asset.mime);
  }
 private:
  struct Asset { std::string mime; fs::path file; std::shared_ptr<const std::string> body; };
  // The file's bytes, read once (IO thread; requests can overlap).
  std::shared_ptr<const std::string> Body(Asset& asset) {
    std::lock_guard lock(body_mutex_);
    if (!asset.body) {
      std::ifstream input(asset.file, std::ios::binary);
      if (!input) return nullptr;
      asset.body = std::make_shared<const std::string>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    return asset.body;
  }
  std::mutex body_mutex_;
  std::shared_ptr<State> state_;
  const std::string interface_locale_;
  std::map<std::string, Asset> assets_;
  IMPLEMENT_REFCOUNTING(UiResources);
};

}  // namespace

CefRefPtr<CefSchemeHandlerFactory> CreateUiResources(std::shared_ptr<State> state, std::filesystem::path directory) {
  return new UiResources(std::move(state), directory);
}
}  // namespace red::main_detail
