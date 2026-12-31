#pragma once
#include <map>
#include <string>
#include <vector>

namespace red {
// Boosts (docs/boosts.md): per-site restyling after Zen's Boosts. A site (host key) has any number of
// named Boosts, at most one of them active. Pure data and script building, no CEF; persistence and
// injection are in windows/boosts.cpp.
// The visual editor's settings (all zero = untouched). BoostCss turns them into CSS.
struct BoostLook {
  int hue = 0;         // 0..359, page tint colour (the pad's big dot)
  int tint = 0;        // 0..100, tint strength (painted by the engine, BoostStore::ColorsFor)
  int hue2 = 0;        // 0..359, accent colour for links, selection and form controls (the small dot)
  int tint2 = 0;       // 0..100, accent strength; 0 leaves the page's own accents
  int brightness = 0;  // -50..50
  int contrast = 0;    // -50..50
  int saturation = 0;  // -50..50
  int dark = 0;        // 1: the engine darkens the page as it paints (BoostStore::ColorsFor), not CSS
  int font = 0;        // 0 = the page's own, else a slot of the font grid (BoostFontStack)
  int size = 0;        // -30..50, percent change of the page size (the editor cycles 10, 25, 50, -10, 0)
  int caps = 0;        // 0 as is, 1 UPPER, 2 lower, 3 Capitalized
  bool Neutral() const { return !tint && !tint2 && !brightness && !contrast && !saturation && !dark && !font && !size && !caps; }
  bool Valid() const;
};
struct Boost {
  bool color = true;  // Zen's colour switch: off keeps the colour settings but does not apply them.
  std::string css;
  BoostLook look;
  std::vector<std::string> zaps;  // Hidden elements (Zap), as CSS selectors.
  // What each Zap hid, for the editor's list ("Header", the element's text...); same length as |zaps|
  // after BoostStore::Set, empty strings where nothing readable was found. Never reaches the CSS.
  std::vector<std::string> zap_labels;
  std::vector<std::string> focus;  // The parts of the page left visible (Focus); empty for none.
  std::vector<std::string> focus_labels;
  bool Empty() const { return css.empty() && look.Neutral() && zaps.empty() && focus.empty(); }
};
// One named Boost of a site. |id| is Sol's (BoostStore::NewId); the name is the person's.
struct BoostEntry {
  std::string id;
  std::string name;
  Boost boost;
};
struct BoostSite {
  std::vector<BoostEntry> boosts;  // In the order they were made.
  std::string active;              // Id of the Boost applied to the site; empty: none.
  const BoostEntry* Find(const std::string& id) const;
  const BoostEntry* Active() const { return active.empty() ? nullptr : Find(active); }
};
// 0 = the page's own font, 1..20 the slots of the editor's font grid. Keep in step with FONTS in
// apps/browser-ui/src/boost-look.ts.
constexpr int kBoostFontCount = 21;
// The CSS font-family of a slot: the font it is meant for, look-alikes other systems ship, a generic
// family last (slot list after Zen's editor). Empty for 0 and out of range.
std::string BoostFontStack(int slot);
constexpr size_t kMaxBoostName = 60;
constexpr size_t kMaxSiteBoosts = 20;
constexpr size_t kMaxBoostCss = 64 * 1024;
constexpr size_t kMaxBoosts = 200;
constexpr size_t kMaxBoostZaps = 100;
constexpr size_t kMaxBoostSelector = 400;
constexpr size_t kMaxBoostLabel = 120;  // Bytes of UTF-8.
constexpr char kDefaultBoostName[] = "My Boost";
// A selector made by the element picker: bounded and unable to leave its rule (no braces, semicolons,
// quotes, comments, at-rules or line breaks).
bool ValidBoostSelector(const std::string& selector);
// Zen's site key check, also for imported files: a plain DNS name or localhost.
bool ValidBoostKey(const std::string& key);
// A readable name the page offered for a picked element: cut to kMaxBoostLabel bytes on a UTF-8
// boundary, control characters turned into spaces, runs of spaces collapsed.
std::string CleanBoostLabel(const std::string& label);
// CSS of the visual settings, Zap and Focus, followed by the user's own CSS.
std::string BoostCss(const Boost& boost);
// A Boost's name as typed: cleaned like a label, cut to kMaxBoostName bytes, kDefaultBoostName when empty.
std::string CleanBoostName(const std::string& name);
// CSS that came from a file someone else made: nothing that loads a resource (url(), image-set(),
// @import...) and no backslash escapes that could spell one (after Zen's import sanitising).
std::string SanitizeImportedCss(const std::string& css);

// "https://www.Example.com:8080/" -> "example.com"; empty for anything that is
// not a plain http(s) DNS name or localhost (IP literals and odd hosts get no Boost).
std::string BoostKeyFromOrigin(const std::string& origin);
// Quoted JavaScript string literal for |text| (safe inside a script source).
std::string JsString(const std::string& text);
// What the picker's bar shows (Zen's zap bar): the editor's localized texts (what to do with no picks,
// with picks, the Done button, a number's tooltip) and the Boost's picks of the mode, numbered.
struct BoostPickerBar {
  std::string add, remove, done, unpick;
  std::vector<std::string> picks, labels;
};
// Isolated-world element picker: "zap", "focus" or "css" (one pick for the code editor); an empty mode
// stops a running picker. It runs in the top frame only (frames are picked as a whole, through their
// container). Reports through the world's redBoostPick binding, as JSON: {"mode","selector","label"}
// (a Zap also {"rect","view"} for its scatter), {"mode","selector","unpick":true} (a number in the bar) or
// {"cancel":true} (Escape, Done).
std::string BoostPicker(const std::string& mode, const BoostPickerBar& bar = {});

// A Zap's scatter: the element breaks into particles of its own pixels as it goes (docs/boosts.md).
// Played once, on the page it was picked on, within seconds of the pick.
struct BoostScatter {
  std::string url;       // The page's address at the pick.
  long long stamp = 0;   // Wall-clock milliseconds of the pick.
  std::string selector;  // The Zap.
  std::string image;     // The picked area as a data: URL (PNG).
  double box[4] = {};    // The element at the pick: x, y, width, height in viewport CSS pixels.
  double crop[4] = {};   // The part of it in the picture (inside the view), same units.
  std::string filter;    // BoostInverseFilter of the page's Boost: the picture already carries that filter.
  double zoom = 1;       // The Boost's page size as a factor.
  bool dark = false;
};
constexpr size_t kMaxBoostScatterImage = 12 * 1024 * 1024;
// The visible part of |box| (x, y, width, height) in a |width| x |height| view, into |crop|; false when
// the numbers are not sane or less than 4x4 pixels is left.
bool BoostScatterCrop(const double box[4], double width, double height, double crop[4]);
// A CSS filter undoing BoostCss's root filter (brightness, contrast, saturation) for overlays
// that show captured pixels; empty when the look sets none.
std::string BoostInverseFilter(const BoostLook& look);
// CSS that turns a page that is dark already light (dark mode's other half, applied by Loader only on
// such pages); empty when the Boost has no dark mode or colours are off.
std::string BoostInvertCss(const Boost& boost);
// Isolated-world script playing |scatter| (WebGL2 particles, a blur without WebGL); empty without a
// picture. It runs before the loader: the element is kept on screen until the particles cover it.
std::string BoostScatterScript(const BoostScatter& scatter);

// What the engine changes while it paints a page (CefDisplayHandler::GetPageColors).
struct BoostColors {
  bool dark = false;
  int accent = 0;       // 0xRRGGBB the page's colours go toward.
  double strength = 0;  // 0..1, 0 leaves them.
  bool Any() const { return dark || strength > 0; }
};
class BoostStore {
 public:
  const BoostSite* Site(const std::string& key) const;
  const BoostEntry* Find(const std::string& key, const std::string& id) const;
  // Adds the Boost or replaces the one with its id; |activate| also makes it the site's active one.
  // A Boost with nothing in it is removed (Zen keeps a new Boost only once it changes something).
  // 0, or an HTTP-like code with |error| set.
  int Put(const std::string& key, BoostEntry entry, bool activate, std::string& error);
  void Remove(const std::string& key, const std::string& id);
  // |id| becomes the active Boost; empty or an unknown id turns the site's Boosts off.
  void SetActive(const std::string& key, const std::string& id);
  // Zen's site panel switch: the Boost becomes active, or nothing is when it already was.
  void ToggleActive(const std::string& key, const std::string& id);
  const std::map<std::string, BoostSite>& All() const { return sites_; }
  void Replace(std::map<std::string, BoostSite> sites) { sites_ = std::move(sites); }
  size_t Count() const;
  // How the engine paints a page of |host| (BoostKeyFromOrigin form): the active Boosts of its site and
  // of its parent domains with colours on (same matching as Loader). The closest site's tint wins.
  BoostColors ColorsFor(const std::string& host) const;
  // 16 hex characters, unique in the store.
  std::string NewId() const;
  // Isolated-world script: applies the CSS of the active Boost of every site whose key is the frame's
  // host or a parent domain of it, and removes what it applied before.
  std::string Loader() const;
 private:
  std::map<std::string, BoostSite> sites_;
};
}  // namespace red
