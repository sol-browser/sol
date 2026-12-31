#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include "app/state.h"
#include "include/cef_browser.h"
#include "site/boost_store.h"

namespace red {
// Boosts (docs/boosts.md). UI thread only.
// Reads the profile's Boosts into |session| (once); false only when a file exists but is unreadable.
bool LoadBoosts(AppSession& session, const std::filesystem::path& file);
// A Boost as a dictionary ({color, css, look, zaps, zapLabels, focus[], focusLabels}) and back. Reading
// checks only the types (false on a wrong one; labels of a wrong type are dropped, they only
// describe); ranges and selectors are BoostStore::Set's.
bool ReadBoost(CefRefPtr<CefDictionaryValue> dictionary, Boost& boost);
CefRefPtr<CefDictionaryValue> WriteBoost(const Boost& boost);
// {id, name, active, boost} for the editor and the site panel.
CefRefPtr<CefDictionaryValue> WriteBoostEntry(const BoostEntry& entry, bool active);
// Writes the Boosts atomically (temp file, then replace); error text on failure, empty on success.
std::string SaveBoosts(const AppSession& session);
// Installs (or renews) the Boost loader in an isolated world of a website page: called when
// the page is created and after each main-frame load, because a registration made before a
// cross-process navigation is lost with the old process.
void InstallBoosts(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);
// Pushes the current Boosts into every installed page, applying edits without a reload.
void RefreshBoosts(AppSession& session);
void ForgetBoostPage(AppSession& session, int browser_id);
// CefDisplayHandler::GetPageColors for a website page at |url|: its Boost's dark mode and tint. The engine
// asks as a new document replaces the old one, which keeps its own colours until then.
bool BoostPageColors(const AppSession& session, const std::string& url, CefRefPtr<CefDictionaryValue> colors);
// Element picker on one page ("zap", "focus" or "css"), its bar showing |text| (add, remove, done,
// unpick: BoostPickerBar) and the picks set with SetBoostPickItems. |picked| receives each
// pick ({mode, selector, label}, {mode, selector, unpick: true} or {cancel: true}) on the UI thread until StopBoostPick or the next
// StartBoostPick, which switches the mode. False when the page has no Boost slot.
bool StartBoostPick(AppSession& session, int browser_id, const std::string& mode,
                    std::function<void(CefRefPtr<CefDictionaryValue>)> picked, std::vector<std::string> text = {});
// The numbered picks of the running picker's bar (the edited Boost's Zaps or Focus parts); applied with
// the next registration (RefreshBoosts).
void SetBoostPickItems(AppSession& session, int browser_id, std::vector<std::string> picks, std::vector<std::string> labels);
void StopBoostPick(AppSession& session, int browser_id);
// A Zap's scatter. Takes a picture of the page's visible area and gives |done| the part |crop| (x, y,
// width, height in CSS pixels of a |width| x |height| view) as a PNG data URL, on the UI thread; empty on
// failure or after 1.5 s.
void CaptureBoostArea(AppSession& session, int browser_id, const double crop[4], double width, double height,
                      std::function<void(std::string)> done);
// Runs |script| (BoostScatterScript) on the page once, with its next registration.
void PlayBoostScatter(AppSession& session, int browser_id, std::string script);
}  // namespace red
