#include "reader/reader_page.h"
#include <cstdio>
#include <string>

int main() {
  int failures = 0;
  auto check = [&](bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "%s\n", description); ++failures; }
  };
  const std::string token = "0123456789abcdef0123456789abcdef";
  const std::string url = "https://sol-reader.invalid/" + token;
  check(red::IsReaderUrl(url) && red::ReaderToken(url) == token, "a reader address carries its token");
  check(red::ReaderToken(url + "?x") == "" && red::ReaderToken("https://sol-reader.invalid/" + token.substr(1)) == "" &&
        red::ReaderToken("https://sol-reader.invalid/0123456789ABCDEF0123456789ABCDEF") == "" && red::ReaderToken("https://reader.invalid/" + token) == "",
        "anything but 32 lowercase hex digits is no token");

  red::ReaderStore store;
  red::ReaderArticle article;
  article.browser = 7; article.source = "https://example.com/a"; article.title = "A <b>title</b> & \"more\"";
  article.content = "<p>Text</p>"; article.reading = "3 min read"; article.lang = "en-GB";
  store.Put(token, article);
  check(store.Allowed(url, 7), "the tab it was made for may load it");
  check(!store.Allowed(url, 8), "another tab may not, even with the address");
  check(!store.Allowed("https://sol-reader.invalid/ffffffffffffffffffffffffffffffff", 7), "an unknown token loads nothing");
  check(store.Get(url, 7)->source == "https://example.com/a", "the reader page knows its source");
  for (int i = 0; i < static_cast<int>(red::ReaderStore::kLimit); ++i) {
    char other[33]; std::snprintf(other, sizeof(other), "%032x", i + 1);
    red::ReaderArticle filler; filler.browser = 9;
    store.Put(other, filler);
  }
  check(!store.Allowed(url, 7), "old articles leave once the store is full");
  store.Put(token, article);
  auto unloaded = store.Take(7);
  check(unloaded.size() == 1 && !store.Allowed(url, 7), "an unloaded tab takes its articles along");
  store.Return(std::move(unloaded), 11);
  check(store.Allowed(url, 11) && !store.Allowed(url, 7) && store.Get(url, 11)->content == article.content,
        "and gets them back under its new browser");
  store.ForgetBrowser(11);
  store.Put(token, article);
  store.ForgetBrowser(7);
  check(!store.Allowed(url, 7), "a closed tab's articles are forgotten");

  const auto html = red::ReaderPageHtml(article);
  check(html.find("<title>A &lt;b&gt;title&lt;/b&gt; &amp; &quot;more&quot;</title>") != std::string::npos &&
        html.find("<h1>A &lt;b&gt;title") != std::string::npos, "the title is text, not markup");
  check(html.find("script-src 'none'") != std::string::npos && html.find("http-equiv=\"Content-Security-Policy\"") != std::string::npos,
        "the page itself blocks scripts");
  check(html.find("lang=\"en-GB\"") != std::string::npos && html.find("dir=\"ltr\"") != std::string::npos, "language and direction");
  check(html.find("<article><p>Text</p></article>") != std::string::npos && html.find("3 min read") != std::string::npos,
        "content and reading time");
  check(html.find("By") == std::string::npos && red::ReaderPageHtml([&] { auto a = article; a.byline = "Ann"; return a; }())
        .find("Ann \xC2\xB7 3 min read") != std::string::npos, "byline and reading time are joined by a UTF-8 middle dot");
  red::ReaderArticle hostile = article;
  hostile.lang = "en\" onload=\"x"; hostile.dir = "rtl\" x"; hostile.hue = 9999;
  const auto guarded = red::ReaderPageHtml(hostile);
  check(guarded.find("onload") == std::string::npos && guarded.find("dir=\"ltr\"") != std::string::npos &&
        guarded.find("--hue:360") != std::string::npos, "language, direction and hue cannot break out of their attributes");
  check(html.find("<a class=\"gear\" href=\"https://sol-reader.invalid/settings\" title=\"Reader settings\"") != std::string::npos,
        "the page has the gear link Sol catches");
  check(html.find(":root[data-theme=sol]{--paper:transparent}") != std::string::npos &&
        html.find("html{background:var(--paper,var(--bg))") != std::string::npos, "the Sol theme leaves the page without a color");
  red::ReaderArticle tinted = article;
  tinted.dark = false; tinted.hue = 30; tinted.chroma = 0;
  check(red::ReaderPageHtml(tinted).find("--bg:oklch(0.945 0.0000 var(--hue))") != std::string::npos, "a grey Sol theme gives a grey page");
  tinted.chroma = 1;
  check(red::ReaderPageHtml(tinted).find("--bg:oklch(0.945 0.0280 var(--hue))") != std::string::npos, "Sol's palette tints the page");
  tinted.chroma = 10;
  check(red::ReaderPageHtml(tinted).find("--bg:oklch(0.945 0.0700 var(--hue))") != std::string::npos, "a vivid theme stays readable");
  red::ReaderSettings settings;
  check(red::ValidReaderSettings(settings), "the defaults are valid");
  for (const auto& bad : {red::ReaderSettings{"mono"}, red::ReaderSettings{"serif", 13}, red::ReaderSettings{"serif", 33},
                         red::ReaderSettings{"serif", 20, "full"}, red::ReaderSettings{"serif", 20, "medium", "double"},
                         red::ReaderSettings{"serif", 20, "medium", "normal", "blue');alert(1);('"}})
    check(!red::ValidReaderSettings(bad) && red::ReaderSettingsScript(bad).empty(), "only known words and sizes, never a script for others");
  settings = {"sans", 24, "wide", "loose", "sepia"};
  const auto styled = red::ReaderPageHtml(article, settings);
  check(styled.find("data-font=\"sans\" data-width=\"wide\" data-spacing=\"loose\" data-theme=\"sepia\" style=\"--size:24px\"") != std::string::npos,
        "the page opens with the saved settings");
  check(red::ReaderPageHtml(article, red::ReaderSettings{"x"}).find("data-font=\"serif\"") != std::string::npos, "invalid settings fall back to the defaults");
  check(red::ReaderSettingsScript(settings) == "(()=>{const r=document.documentElement;r.dataset.font='sans';r.dataset.width='wide';"
        "r.dataset.spacing='loose';r.dataset.theme='sepia';r.style.setProperty('--size','24px')})()", "the open page changes the same attributes");
  red::ReaderStore settings_store;
  settings_store.SetSettings(settings); settings_store.SetSettings(red::ReaderSettings{"x"});
  check(settings_store.Settings() == settings, "the store keeps the last valid settings");
  check(red::ReadingMinutes(0) == 1 && red::ReadingMinutes(1000) == 1 && red::ReadingMinutes(1001) == 2, "reading time rounds up");
  return failures ? 1 : 0;
}
