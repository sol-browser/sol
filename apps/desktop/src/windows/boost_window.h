#pragma once
#include "app/state.h"
#include "include/views/cef_browser_view.h"
#include "include/wrapper/cef_message_router.h"
#include "site/boost_store.h"
namespace red {
// Boost editor (docs/boosts.md): a small movable window owned by the browser window, like
// Settings a trusted UI document with its own IPC. It edits the Boost of the host it was
// opened for; reopening it from another site retargets it. Zap and Focus pick elements on
// the page it was opened from.
class BoostWindow : public std::enable_shared_from_this<BoostWindow> {
 public:
  explicit BoostWindow(std::weak_ptr<State> state) : state_(std::move(state)) {}
  // Edits the Boost |id| of the page's site (made active, as in Zen), or a new one when |id| is empty or
  // unknown; a new Boost is stored only once it changes something.
  void Show(CefRefPtr<CefBrowser> page, const std::string& id);
  void Present();
  CefRefPtr<CefWindow> parent() const;
  void Created(CefRefPtr<CefWindow> window);
  void BrowserCreated(CefRefPtr<CefBrowser> browser);
  void BrowserClosed(int id);
  void Destroyed() { window_ = nullptr; ready_ = false; }
  void Close();
  // Zen closes the editor when another tab is shown or the page leaves its site.
  void ContentActivated(CefRefPtr<CefBrowser> browser);
  void PageNavigated(CefRefPtr<CefBrowser> browser, const std::string& url);
  bool Query(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& request,
             bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
  const std::string& host() const { return key_; }
 private:
  std::string Response(const std::string& picked = "") const;
  void StopPick();
  void Picked(CefRefPtr<CefDictionaryValue> pick);
  // Saves a pick for |key| ("host/id"; dropped when the editor moved to another Boost), playing |scatter|
  // if it has a picture.
  void AddPick(const std::string& key, const std::string& mode, const std::string& selector, const std::string& label,
               int page, BoostScatter* scatter);
  void Resolve(const std::string& picked = "");
  void PickItems();
  void Code(bool open);
  void Export(CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
  void Import(CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
  void Toast(bool saved);
  int Save(Boost boost, std::string& error);
  std::weak_ptr<State> state_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowser> browser_, page_;
  std::string key_, id_, name_, picking_;
  Boost draft_;  // The edited Boost as stored (empty until a new one changes something).
  CefRefPtr<CefMessageRouterBrowserSide::Callback> pending_pick_;
  bool creating_ = false, ready_ = false, code_ = false;
};
void ShowBoostEditor(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& id = "");
}  // namespace red
