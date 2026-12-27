#pragma once
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace red {
// Reader mode (docs/reader-mode.md). The tab navigates to https://sol-reader.invalid/<token>, which Sol
// answers itself (Client::GetResourceRequestHandler) with every script blocked; .invalid names never
// resolve (RFC 2606), so nothing reaches the network. The article lives only in this process, bound to
// the tab that asked for it, so a website cannot open or fill a reader page.
inline constexpr std::string_view kReaderPrefix = "https://sol-reader.invalid/";
// The gear on a reader page links here: Sol opens the reader settings instead (Client::OnBeforeBrowse),
// only for the tab showing its own reader page. Nothing is ever loaded from it.
inline constexpr std::string_view kReaderSettingsUrl = "https://sol-reader.invalid/settings";
// No scripts, plugins, frames, forms, fonts or media; images over https only; Sol's own inline styles.
inline constexpr char kReaderCsp[] =
    "default-src 'none'; img-src https:; style-src 'unsafe-inline'; script-src 'none'; object-src 'none'; "
    "frame-src 'none'; form-action 'none'; base-uri 'none'";

// How reader pages look (Site controls in reader mode; saved in Preferences as "reader").
struct ReaderSettings {
  std::string font = "serif";     // serif | sans
  int size = 20;                  // Text size in CSS px, 14-32.
  std::string width = "medium";   // narrow | medium | wide
  std::string spacing = "normal"; // compact | normal | loose
  std::string theme = "sol";      // sol (Sol's theme when the page opened) | light | sepia | dark
  bool operator==(const ReaderSettings&) const = default;
};
inline bool ValidReaderSettings(const ReaderSettings& value) {
  const auto one_of = [](const std::string& v, std::initializer_list<std::string_view> options) {
    return std::find(options.begin(), options.end(), v) != options.end(); };
  return one_of(value.font, {"serif", "sans"}) && value.size >= 14 && value.size <= 32 &&
         one_of(value.width, {"narrow", "medium", "wide"}) && one_of(value.spacing, {"compact", "normal", "loose"}) &&
         one_of(value.theme, {"sol", "light", "sepia", "dark"});
}
// Applies |value| to an open reader page (Runtime.evaluate through the DevTools protocol: the page
// itself runs no script). Only validated words and a number reach the expression.
inline std::string ReaderSettingsScript(const ReaderSettings& value) {
  if (!ValidReaderSettings(value)) return "";
  return "(()=>{const r=document.documentElement;r.dataset.font='" + value.font + "';r.dataset.width='" + value.width +
         "';r.dataset.spacing='" + value.spacing + "';r.dataset.theme='" + value.theme + "';r.style.setProperty('--size','" +
         std::to_string(value.size) + "px')})()";
}

struct ReaderArticle {
  int browser = 0;   // The tab's browser ID: only it may load the page.
  std::string source, title, byline, site, lang, dir, content;
  std::string reading;  // "5 min read", in the interface language.
  std::string settings_label = "Reader settings";  // The gear's name, in the interface language.
  int length = 0;    // Readability's text length.
  bool dark = true;  // Sol's theme when the reader opened: light or dark, hue and chroma
  int hue = 280;     // multiplier (ThemeChromaScale of its intensity; 0 grey, 1 Sol's palette, up to 10).
  double chroma = 1;
};

inline bool IsReaderUrl(std::string_view url) { return url.starts_with(kReaderPrefix); }
// The 32 hex digits after the prefix, or "" for anything else.
inline std::string ReaderToken(std::string_view url) {
  if (!IsReaderUrl(url)) return "";
  url.remove_prefix(kReaderPrefix.size());
  if (url.size() != 32 || !std::all_of(url.begin(), url.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
    return "";
  return std::string(url);
}
// Minutes at about 1,000 characters a minute (Firefox uses 987 for English).
inline int ReadingMinutes(int length) { return std::max(1, (length + 999) / 1000); }

class ReaderStore {
 public:
  static constexpr size_t kLimit = 24;
  void Put(const std::string& token, ReaderArticle article) {
    std::lock_guard lock(mutex_);
    articles_.emplace_back(token, std::move(article));
    while (articles_.size() > kLimit) articles_.pop_front();
  }
  std::optional<ReaderArticle> Get(std::string_view url, int browser) const {
    const auto token = ReaderToken(url);
    std::lock_guard lock(mutex_);
    for (const auto& [key, article] : articles_)
      if (!token.empty() && key == token && article.browser == browser) return article;
    return std::nullopt;
  }
  bool Allowed(std::string_view url, int browser) const { return Get(url, browser).has_value(); }
  // Read by the IO thread when it serves a reader page.
  void SetSettings(const ReaderSettings& value) {
    if (!ValidReaderSettings(value)) return;
    std::lock_guard lock(mutex_);
    settings_ = value;
  }
  ReaderSettings Settings() const {
    std::lock_guard lock(mutex_);
    return settings_;
  }
  void ForgetBrowser(int browser) {
    std::lock_guard lock(mutex_);
    std::erase_if(articles_, [browser](const auto& entry) { return entry.second.browser == browser; });
  }
  // A tab unloaded for memory takes its articles along and gets them back, under its new browser,
  // when it returns with its history.
  using Articles = std::vector<std::pair<std::string, ReaderArticle>>;
  Articles Take(int browser) {
    std::lock_guard lock(mutex_);
    Articles taken;
    for (auto& entry : articles_) if (entry.second.browser == browser) taken.push_back(std::move(entry));
    std::erase_if(articles_, [browser](const auto& entry) { return entry.second.browser == browser; });
    return taken;
  }
  void Return(Articles articles, int browser) {
    for (auto& [token, article] : articles) { article.browser = browser; Put(token, std::move(article)); }
  }
 private:
  mutable std::mutex mutex_;
  std::deque<std::pair<std::string, ReaderArticle>> articles_;
  ReaderSettings settings_;
};

inline std::string HtmlEscape(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += c;
    }
  }
  return out;
}
// A language tag (letters, digits, hyphens) or "".
inline std::string ReaderLang(std::string_view lang) {
  if (lang.empty() || lang.size() > 35 || !std::all_of(lang.begin(), lang.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-'; })) return "";
  return std::string(lang);
}

// The whole page. |article.content| is DOMPurify's output; the page's CSP is the real guard.
inline std::string ReaderPageHtml(const ReaderArticle& article, ReaderSettings settings = {}) {
  if (!ValidReaderSettings(settings)) settings = {};
  const auto lang = ReaderLang(article.lang);
  const auto dir = article.dir == "rtl" ? "rtl" : "ltr";
  const auto hue = std::to_string(std::clamp(article.hue, 0, 360));
  // "Sol theme": the page in Sol's own colors, like its window background (style.css: lightness by
  // light/dark, chroma by the theme's intensity), a little calmer for long text.
  const double k = std::clamp(article.chroma, 0.0, 10.0);
  const auto color = [&](double lightness, double chroma, double cap, double floor = 0) {
    char text[64];
    std::snprintf(text, sizeof(text), "oklch(%.3f %.4f var(--hue))", lightness, std::clamp(chroma * k, floor, cap));
    return std::string(text);
  };
  const bool dark = article.dark;
  std::string html = "<!doctype html><html";
  if (!lang.empty()) html += " lang=\"" + lang + "\"";
  html += std::string(" dir=\"") + dir + "\" data-font=\"" + settings.font + "\" data-width=\"" + settings.width +
          "\" data-spacing=\"" + settings.spacing + "\" data-theme=\"" + settings.theme + "\" style=\"--size:" +
          std::to_string(settings.size) + "px\"><head><meta charset=\"utf-8\">"
          "<meta http-equiv=\"Content-Security-Policy\" content=\"" + std::string(kReaderCsp) + "\">"
          "<meta name=\"referrer\" content=\"no-referrer\">"
          "<meta name=\"viewport\" content=\"width=device-width\">"
          "<title>" + HtmlEscape(article.title) + "</title><style>"
          ":root{--hue:" + hue + ";color-scheme:" + (article.dark ? "dark" : "light") + ";"
          "--bg:" + (dark ? color(0.215, 0.024, 0.06) : color(0.945, 0.028, 0.07)) + ";"
          "--text:" + (dark ? color(0.9, 0.012, 0.03) : color(0.25, 0.02, 0.045)) + ";"
          "--muted:" + (dark ? color(0.7, 0.02, 0.05) : color(0.48, 0.03, 0.06)) + ";"
          "--accent:" + (dark ? color(0.8, 0.1, 0.17, 0.06) : color(0.47, 0.13, 0.2, 0.08)) + ";"
          "--line:" + (dark ? color(0.33, 0.026, 0.06) : color(0.86, 0.03, 0.07)) + ";"
          "--code:" + (dark ? color(0.26, 0.026, 0.06) : color(0.91, 0.032, 0.07)) + ";"
          "--leading:1.65;--measure:38em;--body:Charter,'Iowan Old Style',Georgia,Cambria,serif}"
          // Settings (ReaderSettings): themes, text, column and spacing.
          ":root[data-theme=light]{color-scheme:light;--bg:#fbfaf8;--text:#202020;--muted:#6b6966;--accent:oklch(0.48 0.14 var(--hue));"
          "--line:#e4e1dc;--code:#f0eeea}"
          ":root[data-theme=sepia]{color-scheme:light;--bg:#f4ecd8;--text:#433422;--muted:#7a6650;--accent:#8a4b1f;"
          "--line:#dfd1b4;--code:#ebdfc4}"
          ":root[data-theme=dark]{color-scheme:dark;--bg:#1b1b1e;--text:#e4e1dc;--muted:#9d9a95;--accent:oklch(0.78 0.1 var(--hue));"
          "--line:#333238;--code:#26262b}"
          ":root[data-font=sans]{--body:'Segoe UI Variable Text','Segoe UI',system-ui,sans-serif}"
          ":root[data-spacing=compact]{--leading:1.45}:root[data-spacing=loose]{--leading:1.9}"
          ":root[data-width=narrow]{--measure:32em}:root[data-width=wide]{--measure:48em}"
          // Sol theme: no page color at all; Sol's window (its theme, Mica or Acrylic) shows through.
          ":root[data-theme=sol]{--paper:transparent}"
          "html{background:var(--paper,var(--bg));color:var(--text)}"
          "body{margin:0;padding:56px 24px 96px;font-size:var(--size,20px);line-height:var(--leading);font-family:var(--body);"
          "text-rendering:optimizeLegibility;-webkit-font-smoothing:antialiased}"
          "main{max-width:var(--measure);margin:0 auto}"
          "header{margin-bottom:2.2em;padding-bottom:1.4em;border-bottom:1px solid var(--line)}"
          ".site{margin:0 0 .6em;font:600 13px/1.3 'Segoe UI Variable Text','Segoe UI',system-ui,sans-serif;"
          "letter-spacing:.02em;color:var(--accent)}"
          "h1{margin:0;font:650 2em/1.18 'Segoe UI Variable Display','Segoe UI',system-ui,sans-serif;letter-spacing:-.01em}"
          ".meta{margin:.9em 0 0;font:14px/1.4 'Segoe UI Variable Text','Segoe UI',system-ui,sans-serif;color:var(--muted)}"
          "article h1,article h2,article h3,article h4{font-family:'Segoe UI Variable Display','Segoe UI',system-ui,sans-serif;"
          "line-height:1.25;margin:1.8em 0 .6em}"
          "article h2{font-size:1.4em}article h3{font-size:1.18em}"
          "p,ul,ol,dl,blockquote,figure,table,pre{margin:0 0 1.1em}"
          "a{color:var(--accent);text-decoration-thickness:1px;text-underline-offset:.15em}"
          "img{display:block;max-width:100%;height:auto;margin:1.4em auto;border-radius:6px}img:not([src]){display:none}"
          "figure{margin:1.6em 0}figcaption{font-size:.8em;color:var(--muted);text-align:center;margin-top:.5em}"
          "blockquote{margin-left:0;padding-left:1em;border-left:3px solid var(--line);color:var(--muted)}"
          "pre,code{font:.82em/1.5 'Cascadia Mono',Consolas,monospace}"
          "code{background:var(--code);padding:.1em .3em;border-radius:4px}"
          "pre{background:var(--code);padding:1em;border-radius:8px;overflow:auto}pre code{background:none;padding:0}"
          "table{display:block;max-width:100%;overflow:auto;border-collapse:collapse;font-size:.85em}"
          "th,td{border:1px solid var(--line);padding:.35em .6em;text-align:start;vertical-align:top}"
          "hr{border:0;border-top:1px solid var(--line);margin:2em 0}sup,sub{line-height:0}"
          "::selection{background:color-mix(in oklch,var(--accent) 35%,transparent)}"
          // The gear: a plain link Sol catches (kReaderSettingsUrl), fixed at the top right.
          ".gear{position:fixed;top:14px;right:14px;width:36px;height:36px;display:grid;place-items:center;border-radius:10px;"
          "color:var(--muted);background:color-mix(in oklch,var(--bg) 82%,var(--text));opacity:.7;transition:opacity .15s,color .15s}"
          ".gear:hover,.gear:focus-visible{opacity:1;color:var(--text)}.gear:focus-visible{outline:2px solid var(--accent);outline-offset:2px}"
          ".gear svg{width:19px;height:19px}@media print{.gear{display:none}}"
          "</style></head><body><a class=\"gear\" href=\"" + std::string(kReaderSettingsUrl) + "\" title=\"" +
          HtmlEscape(article.settings_label) + "\" aria-label=\"" + HtmlEscape(article.settings_label) + "\">"
          // Lucide "settings" (ISC; ui/licenses/lucide-react.txt).
          "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" "
          "stroke-linejoin=\"round\" aria-hidden=\"true\"><path d=\"M9.671 4.136a2.34 2.34 0 0 1 4.659 0 2.34 2.34 0 0 0 3.319 1.915 "
          "2.34 2.34 0 0 1 2.33 4.033 2.34 2.34 0 0 0 0 3.831 2.34 2.34 0 0 1-2.33 4.033 2.34 2.34 0 0 0-3.319 1.915 2.34 2.34 0 0 1-4.659 0 "
          "2.34 2.34 0 0 0-3.32-1.915 2.34 2.34 0 0 1-2.33-4.033 2.34 2.34 0 0 0 0-3.831A2.34 2.34 0 0 1 6.35 6.051a2.34 2.34 0 0 0 3.319-1.915\"/>"
          "<circle cx=\"12\" cy=\"12\" r=\"3\"/></svg></a><main><header>";
  if (!article.site.empty()) html += "<p class=\"site\">" + HtmlEscape(article.site) + "</p>";
  html += "<h1>" + HtmlEscape(article.title) + "</h1><p class=\"meta\">";
  if (!article.byline.empty()) html += HtmlEscape(article.byline) + " \xC2\xB7 ";  // A middle dot, as UTF-8 bytes.
  html += HtmlEscape(article.reading) + "</p></header><article>" + article.content + "</article></main></body></html>";
  return html;
}
}  // namespace red
