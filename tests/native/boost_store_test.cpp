#include "site/boost_store.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

int main() {
  int failures = 0;
  auto check = [&](bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "%s\n", description); ++failures; }
  };
  using red::BoostKeyFromOrigin;
  check(BoostKeyFromOrigin("https://www.Example.com/") == "example.com", "www and case are dropped");
  check(BoostKeyFromOrigin("http://mail.example.com:8080/") == "mail.example.com", "port is dropped");
  check(BoostKeyFromOrigin("http://localhost:3000/") == "localhost", "localhost is allowed");
  check(BoostKeyFromOrigin("http://127.0.0.1:3000/").empty(), "IP literals get no Boost");
  check(BoostKeyFromOrigin("chrome://settings/").empty(), "internal pages get no Boost");
  check(BoostKeyFromOrigin("https://exa mple.com/").empty(), "odd hosts get no Boost");
  check(BoostKeyFromOrigin("https://[::1]/").empty(), "IPv6 literals get no Boost");

  check(red::JsString("a\"b\\c\n") == "\"a\\\"b\\\\c\\n\"", "quotes, backslashes and newlines are escaped");
  check(red::JsString("</style>") == "\"\\u003c/style\\u003e\"", "angle brackets never reach the script as markup");
  check(red::JsString("a\xE2\x80\xA8z") == "\"a\\u2028z\"", "line separator is escaped");

  red::BoostStore store; std::string error;
  const std::string A = "000000000000000a", B = "000000000000000b";
  auto put = [&](const std::string& key, red::Boost boost, const std::string& id = "000000000000000a", bool activate = true) {
    return store.Put(key, red::BoostEntry{id, "", std::move(boost)}, activate, error);
  };
  auto find = [&](const std::string& key, const std::string& id = "000000000000000a") -> const red::Boost* {
    const auto* entry = store.Find(key, id); return entry ? &entry->boost : nullptr;
  };
  check(store.Loader().find("const R=[]") != std::string::npos, "no Boosts, empty rule list");
  check(put("example.com", {true, "h1{color:red}"}) == 0, "set");
  check(find("example.com") && find("example.com")->css == "h1{color:red}", "found");
  check(store.Loader().find("[\"example.com\",\"h1{color:red}\",\"\"]") != std::string::npos, "enabled Boost is in the loader");
  store.SetActive("example.com", "");
  check(find("example.com") && store.Loader().find("example.com") == std::string::npos, "an inactive Boost is kept but not applied");
  check(put("example.com", {true, ""}) == 0 && !find("example.com") && !store.Site("example.com"), "empty CSS removes the Boost");
  check(put("127.0.0.1", {true, "a{}"}) == 400, "invalid key rejected");
  check(store.Put("ok.com", red::BoostEntry{"not-hex", "", {true, "a{}"}}, true, error) == 400, "invalid id rejected");
  check(put("big.com", {true, std::string(red::kMaxBoostCss + 1, 'a')}) == 413, "size limit");
  red::Boost look; look.look.tint = 40; look.look.hue = 200; look.look.brightness = -10; look.look.font = 10; look.look.size = 10; look.look.caps = 1;
  const auto css = red::BoostCss(look);
  check(css.find("brightness(90%)") != std::string::npos && css.find("mix-blend-mode") == std::string::npos, "brightness filter; the tint is the engine's, not CSS");
  { red::Boost accent; accent.look.hue2 = 320; accent.look.tint2 = 60; const auto a = red::BoostCss(accent);
    check(a.find("a,a *{color:hsl(320 75% 62%)") != std::string::npos && a.find("accent-color") != std::string::npos && a.find("html::after") == std::string::npos, "accent shade alone"); }
  check(css.find("Georgia") != std::string::npos && css.find("zoom:110%") != std::string::npos && css.find("uppercase") != std::string::npos, "font, size and case");
  check(red::BoostCss(red::Boost{}).empty(), "neutral settings produce no CSS");
  check(put("look.com", look) == 0 && store.Loader().find("look.com") != std::string::npos, "visual-only Boost is stored and applied");
  look.look.font = red::kBoostFontCount;
  check(put("bad.com", look) == 400 && !find("bad.com"), "out-of-range settings rejected");
  red::Boost cleared; check(put("look.com", cleared) == 0 && !find("look.com"), "neutral and no CSS removes the Boost");
  check(red::ValidBoostSelector("#main > div.card:nth-of-type(2)"), "picker selector accepted");
  for (const char* bad : {"a{}", "a;b", "a\nb", "a /* x */", "", "[x=\"y\"]", "@import", "a}body{"})
    check(!red::ValidBoostSelector(bad), "selector that could leave its rule is rejected");
  red::Boost zapped; zapped.zaps = {"#ad", ".banner"}; zapped.focus = {"#article"};
  const auto zcss = red::BoostCss(zapped);
  check(zcss.find("#ad{display:none !important}") != std::string::npos && zcss.find(".banner{display:none") != std::string::npos, "zaps hide elements");
  check(zcss.find(":not(:is(#article)):not(:is(#article) *):not(:has(:is(#article)))") != std::string::npos, "focus hides everything else");
  check(put("zap.com", zapped) == 0 && find("zap.com"), "zap-only Boost is kept");
  zapped.zaps = {"a{"}; check(put("zap.com", zapped) == 400, "bad zap rejected");
  red::Boost dark; dark.look.dark = 1;
  check(red::BoostCss(dark).find("invert") == std::string::npos, "dark mode is the engine's, not a CSS invert");
  { red::BoostStore darks; std::string failure;
    red::Boost night; night.look.dark = 1;
    darks.Put("example.com", red::BoostEntry{"000000000000000a", "", night}, true, failure);
    check(darks.ColorsFor("example.com").dark && darks.ColorsFor("mail.example.com").dark, "dark on the site and its subdomains");
    check(darks.ColorsFor("example.com").strength == 0, "dark mode alone has no tint");
    check(!darks.ColorsFor("notexample.com").Any() && !darks.ColorsFor("").Any() && !darks.ColorsFor("com").Any(), "not on other sites");
    darks.SetActive("example.com", ""); check(!darks.ColorsFor("example.com").Any(), "an inactive Boost is not dark");
    night.color = false; darks.Put("example.com", red::BoostEntry{"000000000000000a", "", night}, true, failure);
    check(!darks.ColorsFor("example.com").Any(), "the colour switch turns dark mode off too");
    red::Boost red_tint; red_tint.look.tint = 40; red::Boost green_tint; green_tint.look.tint = 100; green_tint.look.hue = 120;
    darks.Put("tint.com", red::BoostEntry{"000000000000000b", "", red_tint}, true, failure);
    darks.Put("sub.tint.com", red::BoostEntry{"000000000000000c", "", green_tint}, true, failure);
    const auto wide = darks.ColorsFor("tint.com"), close = darks.ColorsFor("a.sub.tint.com");
    check(!wide.dark && wide.accent == 0xDF2020 && std::abs(wide.strength - .3) < 1e-9, "the pad's colour and strength");
    check(close.accent == 0x20DF20 && std::abs(close.strength - .75) < 1e-9, "the closest site's tint wins"); }
  { red::Boost night; night.look.dark = 1; night.look.brightness = 10;
    const auto invert = red::BoostInvertCss(night);
    check(invert.find("html{filter:invert(1) hue-rotate(180deg) brightness(110%) !important}") != std::string::npos &&
          invert.find("img,video") != std::string::npos, "an already dark page is turned light, photos turned back");
    check(red::BoostInvertCss(red::Boost{}).empty(), "no dark mode, no invert");
    night.color = false; check(red::BoostInvertCss(night).empty(), "colours off, no invert");
    red::BoostStore only; std::string failure; red::Boost dark_only; dark_only.look.dark = 1;
    only.Put("dark.com", red::BoostEntry{"000000000000000a", "", dark_only}, true, failure);
    const auto loader = only.Loader();
    check(loader.find("[\"dark.com\",\"\",\"html{filter:invert(1)") != std::string::npos, "a dark-mode-only Boost still reaches the loader");
    check(loader.find("o.check()") != std::string::npos && loader.find("DOMContentLoaded") != std::string::npos, "the page is judged again while it loads"); }
  check(red::BoostPicker("zap").find("redBoostPick") != std::string::npos && red::BoostPicker("").find("if(!M){") != std::string::npos, "picker script");
  // Zap and Focus polish (2026-12-21): labels, one picker in the top frame, overlay kept under Focus.
  check(red::CleanBoostLabel("  Trending\n\tnow \x01 ") == "Trending now", "label: control characters and runs of spaces collapse");
  { std::string cyrillic; for (int i = 0; i < 100; ++i) cyrillic += "\xD0\xB6";  // 200 bytes of two-byte letters.
    const auto cut = red::CleanBoostLabel(cyrillic + "z");
    check(cut.size() <= red::kMaxBoostLabel && cut.size() % 2 == 0, "label is cut on a UTF-8 boundary"); }
  { red::Boost labelled; labelled.zaps = {"#a", "#b"}; labelled.zap_labels = {"Ad"}; labelled.focus_labels = {"stale"};
    check(put("labels.com", labelled) == 0, "labelled Boost saved");
    const auto* saved = find("labels.com");
    check(saved && saved->zap_labels.size() == 2 && saved->zap_labels[0] == "Ad" && saved->zap_labels[1].empty(), "one label per Zap, missing ones empty");
    check(saved && saved->focus_labels.empty(), "no Focus, no Focus label");
    labelled.zap_labels = {"A", "B", "C"}; put("labels.com", labelled);
    check(find("labels.com")->zap_labels.size() == 2, "extra labels dropped");
    red::Boost only_labels; only_labels.zap_labels = {"x"}; only_labels.focus_labels = {"y"};
    check(put("labels.com", only_labels) == 0 && !find("labels.com"), "labels alone do not keep a Boost");
    check(red::BoostCss(labelled).find("Ad") == std::string::npos, "labels never reach the CSS"); }
  check(zcss.find(":not(red-boost-picker):not(red-boost-dust)") != std::string::npos, "Focus keeps the picker outline and Zap dust visible");
  { red::BoostPickerBar bar; bar.done = "Esc </script> \"done\""; bar.picks = {"#ad"}; bar.labels = {"Ad"};
    const auto picker = red::BoostPicker("zap", bar);
    check(picker.find("done:\"Esc \\u003c/script\\u003e \\\"done\\\"\"") != std::string::npos, "bar texts are escaped string literals");
    check(picker.find("picks:[[\"#ad\",\"Ad\"]]") != std::string::npos, "the bar numbers the picks");
    check(picker.find("const mine=ev=>") != std::string::npos && picker.find("if(ev.isTrusted&&!mine(ev))") != std::string::npos, "the bar's own clicks reach it");
    check(picker.find("if(window!==top)return") != std::string::npos, "picker runs in the top frame only");
    check(picker.find("if(!M){g.__redPickAt=null;return}") < picker.find("if(window!==top)return"), "stopping reaches every frame");
    check(picker.find("pointer-events:none !important") != std::string::npos, "frames are picked through their container"); }
  // Zap scatter (2026-12-21): the picture's crop, the filter undone, the one-shot script.
  { double crop[4] = {};
    const double inside[4] = {10, 20, 100, 50};
    check(red::BoostScatterCrop(inside, 800, 600, crop) && crop[0] == 10 && crop[1] == 20 && crop[2] == 100 && crop[3] == 50, "crop: a box inside the view");
    const double partly[4] = {-40, 580, 100, 100};
    check(red::BoostScatterCrop(partly, 800, 600, crop) && crop[0] == 0 && crop[1] == 580 && crop[2] == 60 && crop[3] == 20, "crop: only the visible part");
    const double outside[4] = {900, 10, 50, 50}, tiny[4] = {10, 10, 3, 50}, odd[4] = {std::nan(""), 0, 10, 10};
    check(!red::BoostScatterCrop(outside, 800, 600, crop) && !red::BoostScatterCrop(tiny, 800, 600, crop) && !red::BoostScatterCrop(odd, 800, 600, crop), "crop: nothing to picture");
    check(!red::BoostScatterCrop(inside, 0, 600, crop) && !red::BoostScatterCrop(inside, 800, 1e9, crop), "crop: insane view"); }
  { red::BoostLook plain; check(red::BoostInverseFilter(plain).empty(), "no page filter, nothing to undo");
    red::BoostLook l; l.dark = 1; l.brightness = 25; l.saturation = -50;
    check(red::BoostInverseFilter(l) == "saturate(2.0000) brightness(0.8000)", "inverse filter: reciprocals in reverse order, nothing for dark mode"); }
  { red::BoostScatter scatter; scatter.url = "https://example.com/a"; scatter.selector = "#ad"; scatter.stamp = 1234;
    const double box[4] = {1, 2, 30, 40}; std::copy(box, box + 4, scatter.box); std::copy(box, box + 4, scatter.crop);
    check(red::BoostScatterScript(scatter).empty(), "no picture, no scatter");
    scatter.image = "javascript:alert(1)"; check(red::BoostScatterScript(scatter).empty(), "only PNG data URLs");
    scatter.image = "data:image/png;base64,AAAA</script>"; scatter.selector = "#a\"b";
    const auto script = red::BoostScatterScript(scatter);
    check(script.find("q:\"#a\\\"b\"") != std::string::npos && script.find("</script>") == std::string::npos, "scatter strings are escaped literals");
    check(script.find("location.href!==E.u") != std::string::npos && script.find("E.s)>5000") != std::string::npos, "scatter plays only on its page, right after the pick");
    check(script.find("if(window!==top") != std::string::npos && script.find("prefers-reduced-motion") != std::string::npos, "top frame only, not with reduced motion");
    check(script.find("r:[1.00,2.00,30.00,40.00]") != std::string::npos && script.find("s:1234") != std::string::npos, "box and stamp");
    scatter.image = "data:image/png;base64," + std::string(red::kMaxBoostScatterImage, 'A');
    check(red::BoostScatterScript(scatter).empty(), "oversized picture dropped"); }
  { const auto picker = red::BoostPicker("zap");
    check(picker.find("rect:[r.left,r.top,r.width,r.height],view:[innerWidth,innerHeight]") != std::string::npos, "a Zap reports the element's box");
    check(picker.find("clearTimeout(wait)") != std::string::npos, "a rebuilt picker cancels the local fallback"); }
  check(zcss.find(":not(red-boost-scatter)") != std::string::npos, "Focus keeps the scatter overlay visible");
  // Zen's model (2026-12-21): named Boosts per site, at most one active.
  { red::BoostStore sites; std::string failure;
    const auto entry = [](const std::string& id, const char* css, const char* name = "") { return red::BoostEntry{id, name, red::Boost{true, css}}; };
    check(sites.Put("site.com", entry(A, "a{}", "  Reading\n mode "), true, failure) == 0 && sites.Put("site.com", entry(B, "b{}"), false, failure) == 0, "two Boosts on one site");
    check(sites.Site("site.com")->boosts.size() == 2 && sites.Site("site.com")->active == A, "the second was added inactive");
    check(sites.Find("site.com", A)->name == "Reading mode" && sites.Find("site.com", B)->name == red::kDefaultBoostName, "names cleaned, default name");
    check(sites.Loader().find("a{}") != std::string::npos && sites.Loader().find("b{}") == std::string::npos, "only the active Boost applies");
    sites.ToggleActive("site.com", B);
    check(sites.Site("site.com")->active == B && sites.Loader().find("b{}") != std::string::npos && sites.Loader().find("a{}") == std::string::npos, "toggling another switches over");
    sites.ToggleActive("site.com", B);
    check(sites.Site("site.com")->active.empty() && sites.Loader().find("site.com") == std::string::npos, "toggling the active one turns the site off");
    sites.SetActive("site.com", "ffffffffffffffff"); check(sites.Site("site.com")->active.empty(), "an unknown id activates nothing");
    sites.SetActive("site.com", A); sites.Remove("site.com", A);
    check(sites.Site("site.com")->active.empty() && sites.Site("site.com")->boosts.size() == 1, "removing the active Boost leaves the site off");
    sites.Remove("site.com", B); check(!sites.Site("site.com"), "the last Boost takes the site with it");
    for (size_t i = 0; i < red::kMaxSiteBoosts; ++i) sites.Put("many.com", entry(sites.NewId(), "a{}"), false, failure);
    check(sites.Put("many.com", entry(sites.NewId(), "a{}"), false, failure) == 409, "a site holds at most kMaxSiteBoosts Boosts");
    const auto id = sites.NewId(); check(id.size() == 16 && id.find_first_not_of("0123456789abcdef") == std::string::npos && !sites.Find("many.com", id), "new ids are fresh hex"); }
  check(red::CleanBoostName("") == red::kDefaultBoostName && red::CleanBoostName(std::string(200, 'x')).size() == red::kMaxBoostName, "name default and length");
  check(red::SanitizeImportedCss("a{background:URL(http://x/y.png) red}@import 'evil.css';b{x:u\\72l(z)}") == "a{background:none red} b{x:u72l(z)}", "imported CSS loads nothing");
  check(red::BoostFontStack(0).empty() && red::BoostFontStack(red::kBoostFontCount).empty() && red::BoostFontStack(1) == "system-ui" &&
        red::BoostFontStack(20).find("fantasy") != std::string::npos, "font grid slots");
  { red::Boost muted; muted.color = false; muted.look.dark = 1; muted.look.tint = 50; muted.look.font = 9;
    const auto muted_css = red::BoostCss(muted);
    check(muted_css.find("invert") == std::string::npos && muted_css.find("html::after") == std::string::npos && muted_css.find("Times New Roman") != std::string::npos, "the colour switch keeps fonts, drops colours"); }
  return failures ? 1 : 0;
}
