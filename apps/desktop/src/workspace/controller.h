#pragma once
#include <functional>
#include <map>
#include <memory>
#include <set>
#include "app/state.h"
#include "trust_policy.h"
#include "reader/reader_page.h"
#include "storage/tree_store.h"
#include "workspace/media_track.h"
#include "integrations/github_pulls.h"
#include "workspace/recent_cycle.h"
#include "windows/tab_thumbnails.h"
#include "windows/page_corners.h"
#include "include/cef_thread.h"

namespace red {
class IntegrationPreviews;
class XUnread;
class RedditUnread;
class WhatsAppUnread;
// How a tab's link is copied. All but Address leave out tracking parameters; Markdown and Rich carry the title.
enum class LinkFormat { Address, Clean, Markdown, Rich };
class WorkspaceController : public std::enable_shared_from_this<WorkspaceController> {
 public:
  using Reply = std::function<void(int, const std::string&, CefRefPtr<CefDictionaryValue>)>;
  explicit WorkspaceController(std::weak_ptr<State> state) : state_(std::move(state)) {}
  // The session and its settings, before Start (cold start: links from other apps are sorted
  // into Little Sol or tabs by Settings > Links before the workspace loads).
  void PrepareSession();
  void Start();
  void Stop();
  void Handle(CefRefPtr<CefDictionaryValue> request, Reply done);
  CefRefPtr<CefDictionaryValue> Snapshot() const;
  // The revision the next Snapshot() carries (a snapshot stores it as a double).
  double revision() const { return revision_; }
  int sidebar_request() const { return sidebar_request_; }  // Last browser-menu sidebar request (snapshot sidebarRequest.id).
  // Archived tabs of every Space (not in Snapshot()), newest order left to the UI.
  CefRefPtr<CefListValue> ArchiveSnapshot() const;
  bool IsArchived(const std::string& id) const;
  int ArchivedCount() const;
  void DescribeWelcomeSites(CefRefPtr<CefDictionaryValue> response) const;
  void AddWelcomeFavorites(std::vector<std::string> sites, Reply done);
  double tree_revision() const { return static_cast<double>(tree_.revision); }
  CefRefPtr<CefDictionaryValue> ThemeSnapshot() const;
  // Layout only (live sidebar/DevTools divider drags): sidebar width and the
  // DevTools dock, no tree. The renderer merges it into its last snapshot.
  CefRefPtr<CefDictionaryValue> LayoutSnapshot() const;
  bool ready() const { return ready_ && !shutting_down_; }
  std::string ActiveSpaceName() const {
    const auto* space=tree_.ActiveSpace();return space?space->name:"Your space";
  }
  const std::string& ActiveSpaceId() const { return tree_.active_space; }
  void SendLittlePage(const std::string& space_id, Reply done);
  void SetObserver(std::function<void(CefRefPtr<CefDictionaryValue>)> observer);
  void ReceiveSharedTree(const TreeSnapshot& tree);
  std::shared_ptr<BrowsingProfile> ProfileForNode(const std::string& id) const;
  // Live Folders (workspace/live_folder_controller.cpp): the window became active, or a
  // github.com page loaded in it. Rows are asked again (reused for two minutes).
  void RefreshLiveFolders(bool force = false);
  bool HasLivePull(const std::string& folder, const std::string& key, bool require_expanded = true) const;
  // The favicons of |id|'s profile without starting that Chromium profile (sidebar rows of
  // another profile's Favorites or Spaces must not load it, with its extensions).
  std::shared_ptr<FaviconCache> FaviconsForNode(const std::string& id) const;
  bool MoveToNewWindow(const std::string& id);
  void DetachedReady(const std::string& id);
  std::optional<TreeNode> DetachedSeed(const std::string& id) const;
  std::optional<std::string> SavedPreview(const std::string& id) const;
  std::shared_ptr<IntegrationPreviews> integration_previews() const { return integration_previews_; }
  std::shared_ptr<XUnread> x_unread() const { return x_unread_; }
  std::shared_ptr<RedditUnread> reddit_unread() const { return reddit_unread_; }
  std::shared_ptr<WhatsAppUnread> whatsapp_unread() const { return whatsapp_unread_; }
  const std::string& ActiveNode() const { return tree_.active_id; }
  bool RoutesProtectedMedia(const std::string& url) const;
  bool IsProtectedMedia(const std::string& node) const { return protected_media_mounts_.contains(node); }
  bool IsProtectedMediaBrowser(int browser_id) const;
  bool ActiveProtectedMedia() const { return IsProtectedMedia(ActiveNode()); }
  bool ControlProtectedMedia(const std::string& action);
  std::string ProtectedMediaUrl(const std::string& node) const;
  void HandleTabDrag(CefRefPtr<CefDictionaryValue> request, Reply done);
  // The pointer was released during a tab drag that its document no longer
  // reports (the floating sidebar slid away and lost the pointer): finish it here.
  void FinishTabDragAtRelease() { if (tab_drag_) FinishTabDrag(tab_drag_->id, true); }
  // A tab dropped here: the command, the new pane, and the whole layout it
  // would produce (each page's card now and after the drop; screen pixels).
  struct SplitDropCard { std::string id; CefRect from, to; bool added = false; };
  // |neutral|: over the page area but not on a drop target: the preview stays
  // up showing the layout as it is (no flicker), and a release does nothing.
  struct SplitDrop { TreeCommand command; CefRect preview; CefRect area; std::vector<SplitDropCard> cards; bool neutral = false; };
  std::optional<SplitDrop> SplitDropAt(const std::string& id, POINT screen);
  void OpenMovedTab(const std::string& id, const std::string& url);
  // Live tab transfer between windows (docs/multi-window.md): the source lets
  // go of a page without closing it (its entry is removed when |remove_entry|,
  // a Today tab leaving this window's data), and the destination adopts that
  // same browser for one of its entries. Null/false when the page cannot move
  // live right now (loading/closing, Link Peek, split); callers then reload.
  CefRefPtr<CefBrowser> ReleaseForTransfer(const std::string& id, bool remove_entry);
  bool CanTransfer(const std::string& id) const;
  bool AdoptPage(CefRefPtr<CefBrowser> browser, const std::string& node_id, bool foreground = true);
  void RegisterNamedTab(CefRefPtr<CefBrowser> browser, const std::string& url, int opener_id, bool foreground);
  // A tab's Link Peek moves with it: the source parks an open preview and
  // lets go of its page (false: it has one that cannot move now); the
  // destination keeps it parked for the tab, so it reopens when shown.
  struct MovingPeek { std::string id, url; CefRefPtr<CefBrowser> browser; int origin_x = 0, origin_y = 0; };
  bool ReleasePeekForTransfer(const std::string& opener, std::optional<MovingPeek>& peek);
  void AdoptPeek(const std::string& opener, const MovingPeek& peek);
  void OpenDetachedCopy(const TreeNode& seed, std::function<void()> ready);
  CefRefPtr<CefBrowser> LiveBrowser(const std::string& id) const;
  void OnCreated(CefRefPtr<CefBrowser> browser, const std::string& node_id);
  void OnClosed(int browser_id, const std::string& last_url);
  void OnPageChanged(CefRefPtr<CefBrowser> browser);
  void OnPageFocused(CefRefPtr<CefBrowser> browser);
  void OnPageActivationRequested(int browser_id);
  bool NativePageActivationPending() const { return native_page_activation_pending_; }
  bool RouteLinkPeek(CefRefPtr<CefBrowser> source,const std::string& url,bool force);
  bool IsLinkPeekBrowser(int browser) const;
  bool HasLinkPeek() const { return !link_peek_id_.empty(); }
  bool CanSplitLinkPeek() const;
  void DismissLinkPeek(std::function<void(bool)> after = {});
  void OnLoadFinished(CefRefPtr<CefBrowser> browser);
  // Native page metadata is untrusted text; automatic titles persist separately
  // from explicit user names.
  void OnTitleChanged(CefRefPtr<CefBrowser> browser);
  void OnFaviconChanged(CefRefPtr<CefBrowser> browser, const std::vector<CefString>& urls);
  void OnDocumentStarted(int browser, const CefString& url);
  void OnTopLevelNavigation(int browser, const CefString& url, bool redirect);
  void OnDownloadCompleted(CefRefPtr<CefBrowser> browser, const std::string& original_url);
  void OpenNewTab();
  void FocusAddress();
  // Asks the docked sidebar to start one of its own flows: newSpace, editSpace, newFolder.
  void RequestSidebar(const std::string& action);
  void CloseActive();
  // Protected content was just installed: opens |url| in a protected tab, then closes
  // the ordinary tab that could not play it (docs/codecs.md#protected-content-install).
  void ReopenProtected(const std::string& url);
  void CycleTab(bool reverse);
  // Ctrl+Tab: the recently used order (workspace/recent_cycle.h).
  void CycleRecentTab(bool reverse);
  // Ctrl+W while the switcher strip is open: closes the selected tab (not the current one). False when not handled.
  bool CloseCycleSelection();
  // Copies the active tab's link: as it is (the top bar's copy-link button), or as |format| says.
  void CopyActiveLink(LinkFormat format = LinkFormat::Address);
  void OnMediaResult(int browser, int id, const std::string& json);
  // CefDisplayHandler::OnMediaSessionChanged (engine patch 09) for a workspace page.
  void OnMediaSession(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> info);
  // The space at |index| in switcher order, if there is one.
  void SwitchSpaceAt(int index);
  // |initiator|: the website page whose link this is (http/https), so the
  // new page loads as that page's link, not as a typed address.
  // |opener|: the page the link was clicked in; its Today tab gets the new tab right below it.
  void OpenLink(const std::string& url, bool foreground, Reply done = {}, const std::string& initiator = "",
                CefRefPtr<CefBrowser> opener = nullptr);
  void QueueExternalUrls(const std::vector<std::string>& urls, bool os_launch = false);
  // Website links from other apps (Settings > Links): each opens in its own Little Sol, with this
  // window as its source, once this window is ready. A link that cannot open there becomes a tab.
  void QueueLittleSolLinks(const std::vector<std::string>& urls);
  // Whether a link from another app opens in Little Sol rather than as a tab.
  // Ctrl+Alt+N: opens this hidden Little Sol's command bar on its own, once the window is ready.
  // Finish shows the window with the page the bar opened, or closes it when nothing was opened.
  void StartLittleSolLauncher(int attempts = 100);
  void FinishLittleSolLauncher(bool opened);
  // A local file the person opened (dropped on a page): file:/// only.
  void OpenFile(const std::string& url, bool foreground);
  // A new tab for an address the person typed: a website or a local file.
  void OpenTyped(const std::string& url, Reply done);
  // Reopens a page an extension asked Chrome to open as a foreground Today tab.
  bool AdoptExtensionPage(const std::string& url, const std::string& profile = "");
  // Opens (or activates) an internal page tab (history, downloads).
  void OpenInternalPage(std::string_view url, const std::string& title);
  void OpenHistoryPage() { OpenInternalPage(kHistoryUrl, "History"); }
  void OpenDownloadsPage() { OpenInternalPage(kDownloadsUrl, "Downloads"); }
  // Any internal page by its address (a board opens under the name "Easel" until its page reports its own).
  void OpenInternalAddress(std::string_view url) {
    OpenInternalPage(url, url == kHistoryUrl ? "History" : url == kDownloadsUrl ? "Downloads" : url == kEaselsUrl ? "Easels" : "Easel");
  }
  // Library's Downloads section, or the downloads page where Library is
  // unavailable (Little Sol, private windows, fullscreen). |toggle| closes the
  // Library when Downloads is already on screen (Ctrl+J).
  void OpenDownloads(bool toggle = false);
  // Library's Easels section, or sol://easels where Library is unavailable.
  void OpenEasels();
  void ToggleDownloads() { OpenDownloads(true); }
  // Ctrl+Shift+T: closed Today tabs are archived; restore the latest one.
  void ReopenClosed();
  // Sidebar menu: duplicate a tab as a new Today tab; mute a live tab (this
  // session only). Return an HTTP-like status and an error for the shell.
  int Duplicate(const std::string& id, std::string& error);
  // Sidebar tab menu actions (tab_menu_actions.cpp).
  int CopyTabLink(const std::string& id, std::string& error, LinkFormat format = LinkFormat::Address);
  int SetPinnedPage(const std::string& id, std::string url, const std::string& title, std::string& error, Reply done = {});  // Empty url: current page.
  void SetXBadgeHidden(const std::string& id, bool hidden, Reply done);
  void SetKeepLoaded(const std::string& id, bool keep, Reply done);
  // Archives the Today tabs of |id|'s space: the others, those below it, or (|all|, the divider's Clear) every one.
  int ArchiveTodayTabs(const std::string& id, bool below, std::string& error, bool all = false);
  int MoveToNewSpace(const std::string& id, std::string& error);
  int SetMuted(const std::string& id, bool muted, std::string& error);
  // Visible, user-dismissable message in the trusted UI.
  void Notify(const std::string& text);
  // |animate| glides the page edge to the new rail width (Library open,
  // close and section changes) instead of moving it at once.
  void SetSidebarVisible(bool visible, bool live = false, bool animate = false);
  void ResizeWindow(bool size_only);
  bool SetLibraryOpen(bool open);
  bool SetLibrarySection(const std::string& section);
  // The shell's page card started glide |id| |elapsed_ms| ago: the page edge
  // starts on the same clock. Stale ids are ignored.
  void StartLibraryGlide(int id, double elapsed_ms);
  void SetSidebarWidth(int width, bool save, Reply done);
  // Live preview while dragging (save=false), persisted on release. Also
  // re-resolves the System mode against Windows' current app mode.
  void SetTheme(const Theme& theme, bool save, Reply done, const std::string& space = "");
  // Drops an unsaved theme preview: the active space's saved theme shows again.
  void RevertThemePreview();
  static void ApplyTheme(const std::shared_ptr<State>& state);
  // Address bar placement (Settings > Appearance): whether |state|'s window
  // uses the sidebar address layout. Little Sol keeps its top bar.
  static bool WantsSidebarAddress(const std::shared_ptr<State>& state);
  // Applies a changed placement: page and sidebar move to the new top, the
  // caption strip arms or disarms, and both sidebar hosts get the snapshot.
  void ApplyToolbarLayout();
  // Lays the page out at State::PageTop() (the title bar reveal moved it).
  // |settled|: the last step, a full snapshot; otherwise a layout-only one.
  void LayoutPageTop(bool settled);
  // The window view's own background: transparent behind a system backdrop.
  static cef_color_t WindowBackground(const std::shared_ptr<State>& state);
  // {method, hue, intensity, mode: "light"|"dark"|"system", noise, save}.
  static bool ParseThemeCommand(CefRefPtr<CefDictionaryValue> d, Theme& theme, bool& save);
  void TogglePin();
  void Navigate(const std::string& url, Reply done);
  void NavigatePinned(const std::string& id, const std::string& url, Reply done);
  void Close(const std::string& id, bool archive, Reply done = {});
  void CancelClose(int browser_id);
  bool PrepareShutdown(std::function<void(bool)> done);
  void CancelShutdown();
  bool WindowClosing() const { return shutting_down_; }
  bool OnCrashed(CefRefPtr<CefBrowser> browser);
  void Reload(bool bypass = false);
  // Developer mode applies in this window (the preference; probes only with --probe-developer-mode).
  bool DeveloperMode() const;
  // Developer mode is on and |url| is a local or .test site (navigation/development_page.h).
  bool DevelopmentPage(const std::string& url) const;
  void DeveloperAction(CefRefPtr<CefDictionaryValue> request, Reply done);
  // Refresh the site toolbar and tab labels after a per-origin change.
  void DeveloperModeChanged() { Publish(); }
  void NavigateHistory(bool forward);
  bool SplitResizeHovered(const std::string& anchor) const;
  // Ctrl+Alt+arrows: focus the neighbouring pane of the split on screen.
  bool FocusSplitNeighbour(int dx, int dy);
  // Ctrl+Alt+Enter: expand the focused pane or restore the split.
  bool ToggleSplitExpand();
  bool AutoArchiveBusy() const;
  bool AutoArchiveProtected(const std::string& id) const;
  // Memory unloading: a page may close without losing where it is (Today
  // keeps its current address; Pinned/Favorites only at their saved one).
  bool UnloadKeepsPlace(const std::string& id, bool under_pressure = false) const;
  void AutoArchiveUnload(const std::string& id, std::function<void(bool)> done, bool under_pressure = false);
  // Sidebar hover: starts loading an unloaded Pinned or Favorite page in the
  // background (preference preload_on_hover). Not opened within
  // kPreloadLifetimeMs, it leaves memory again.
  void PreloadSaved(const std::string& id);
  static constexpr int kPreloadLifetimeMs = 10 * 60 * 1000;
  bool AutoArchiveClosing(int browser) const;
  void ProtectMediaRequest(int browser) { auto_archive_media_.insert(browser); }
  void TouchAudibleActivity(int browser);
  bool IsClosing() const { return !closing_.empty(); }
  void AttachContent() { ApplyStartup(); EnsureActive(); Publish(); DrainExternalUrls(); }
  // Re-send the snapshot after browser-owned state outside the tree changed.
  void Refresh() { Publish(); }
  void ImportZen(const TreeSnapshot& incoming, Reply done, bool first_run = false);
  // Today tabs in the current Space that load only when selected, in this order.
  void AddWaitingTabs(std::vector<std::pair<std::string, std::string>> titles_and_urls, Reply done);
  // Cloud sync (app/sync_service.cpp): replaces the tree with |next| if the
  // store is still at |revision|; pages of removed entries close as for a
  // deleted space. |done(false)|: the tree changed meanwhile, or it failed.
  void ApplySyncedTree(TreeSnapshot next, std::int64_t revision, std::function<void(bool)> done);
 private:
  void UpdateIntegrationPreviews();
  std::shared_ptr<IntegrationPreviews> integration_previews_;
  std::shared_ptr<XUnread> x_unread_;  // X's unread count without a loaded X tab.
  std::shared_ptr<RedditUnread> reddit_unread_;  // Reddit's inbox count without a loaded Reddit tab.
  std::shared_ptr<WhatsAppUnread> whatsapp_unread_;  // Periodic hidden WhatsApp checks.
  void ApplyStartup();
  bool HandleLinkPeek(CefRefPtr<CefDictionaryValue> request,Reply done);
  CefRefPtr<CefDictionaryValue> DescribeLinkPeek() const;
  void FinishLinkPeekClose();
  bool ParkLinkPeek();
  void ResumeLinkPeek();
  void CloseParkedPeek(const std::string& source);
  bool IsPeekPage(const std::string& id) const;
  // Sidebar media player (media_controller.cpp).
  void UpdateMedia();
  void PollMedia();
  CefRefPtr<CefListValue> DescribeMedia() const;
  bool HandleMedia(CefRefPtr<CefDictionaryValue> request, Reply done);
  bool HandleLiveFolder(CefRefPtr<CefDictionaryValue> request, Reply done);
  // From FlushPublish: a live folder shown in a new Space, made, expanded, or on another profile.
  void UpdateLiveFolders();
  void AskLiveRows(const std::string& profile, bool force);
  CefRefPtr<CefDictionaryValue> DescribeLiveFolder(const TreeNode& folder) const;
  // The live GitHub folders of the active Space (not archived), by browsing profile.
  std::vector<const TreeNode*> ShownLiveFolders() const;
  // A tab opened from a Live Folder row (a child at a row's address): unloading it brings the row back.
  bool IsLiveRowTab(const TreeNode& tab) const;
  const SplitGroup* SelectedSplit() const;
  void FinishTabDrag(const std::string& id, bool dropped);
  struct TabDrag {
    std::string id, previous, space;
    bool restored = false;
  };
  // Adds |page| to the split |group| next to |target| (-1: the whole area) at |edge|.
  std::optional<TreeCommand> SplitAddCommand(const SplitGroup& group, const std::string& page, int target, SplitEdge edge) const;
  // Applies |layout| to the selected split now and saves it (keyboard, presets).
  void CommitSplitLayout(const SplitGroup& group, const SplitNode& layout, bool linked, Reply done);
  std::optional<TabDrag> tab_drag_;
  void EnsurePage(const std::string& id);
  bool HandleSplit(CefRefPtr<CefDictionaryValue> request, Reply done);
  CefRefPtr<CefDictionaryValue> DescribeSplitView() const;
  void ResizeSplitTick(unsigned generation);
  void Dispatch(TreeCommand command, Reply done, bool internal = false, bool exact_activation = false);
  void Complete(TreeResult result, Reply done, bool shared = false);
  void CompleteMetadata(TreeResult result, Reply done);
  void UnloadForMove(const std::string& id);
  void RemoveDetachedToday(const std::string& id);
  void EnsureActive();
  void DrainExternalUrls();
  // Gives the page the space beside a docked sidebar of |width|.
  void LayoutSidebar(double width, bool settled);
  // Prepares the page edge's glide from rail width |from| to |to| (kLibraryGlideMs);
  // it starts when the shell's page card starts (StartLibraryGlide) or after
  // kLibraryGlideHandshakeMs.
  void BeginRail(int from, int to);
  bool StartRail(int generation, double elapsed_ms);
  // One display frame of the glide (StartDisplayPacer); false once it is over.
  bool StepRail(int generation);
  int rail_generation_ = 0, rail_from_ = 0, rail_to_ = 0, rail_frames_ = 0;
  bool rail_pending_ = false, rail_running_ = false, rail_acknowledged_ = false;
  long long rail_started_ = 0, rail_requested_ = 0;
  // Probe only: sidebar layout evidence once no page is being revealed.
  static void RecordSidebarLayout(std::weak_ptr<State> weak, int attempts);
  void Publish();
  void FlushPublish();
  Reply Ordered(Reply done);
  bool publish_pending_ = false;
  void PublishTheme();
  void PublishLayout();
  void SavePageTitle(const std::string& id);
  void FlushPageTitle(const std::string& id);
  void FinishClose(const std::string& id, bool archive, Reply done, const std::string& last_url = "");
  void RemoveFolder(TreeCommand command, Reply done);
  void ChangeProfile(TreeCommand command, Reply done);
  // Unloads the live pages |selected| picks (every window of this workspace),
  // each through its own close dialogs, then dispatches |command|.
  void UnloadThenDispatch(std::function<bool(WorkspaceController&, const TreeNode&)> selected, TreeCommand command, Reply done,
                          const std::string& peek_error, const std::string& cancelled_error);
  void CancelFolderRemoval();
  struct FolderRemoval;
  std::shared_ptr<FolderRemoval> folder_removal_;
  std::set<std::string> removing_folder_nodes_;
  // |space|: create the tab in that Space of this window's tree instead of the active one.
  void OpenPage(const std::string& url, const std::string& title, bool foreground, Reply done, const std::string& initiator = "",
                const std::string& after = "", const std::string& space = "");
  // Little Sol (workspace/little_window_controller.cpp): one page; other pages open in a workspace window.
  bool LittleWindowHasPage() const;
  bool LittleWindowRejects(const TreeCommand& command) const;
  std::shared_ptr<State> LittleTargetWindow(const std::string& space_id);
  std::string LittleLinkSpace() const;
  void OpenFromLittleWindow(const std::string& url, const std::string& title, bool foreground, Reply done, const std::string& initiator);
  // Creates the live page for |id|; a page opened from a website's link starts
  // empty and then loads |url| with that page as initiator (engine patch 02).
  bool CreateLive(const std::string& url, const std::string& id);
  bool CanOpen() const;
  std::weak_ptr<State> state_;
  CefRefPtr<CefThread> worker_;
  std::shared_ptr<AppSession> session_;
  std::shared_ptr<WorkspaceData> data_;
  TreeSnapshot tree_;
  std::map<std::string, CefRefPtr<CefBrowser>> sessions_;
  std::map<std::string, std::string> protected_media_mounts_;
  std::set<std::string> protected_media_paused_;
  void OnProtectedMediaChanged(int browser_id);
  void RequestTabFavicon(CefRefPtr<CefBrowser> browser, const std::string& host, const CefString& url);
  // Links opened one after another from the same tab line up below it in click order (Chrome):
  // the opener and the last tab opened from it.
  std::string link_opener_, link_last_;
  std::map<int, std::string> browser_nodes_;
  std::set<std::string> creating_;
  std::set<std::string> preloading_;  // Loaded by hover and not opened yet (PreloadSaved).
  std::map<std::string, unsigned long long> closed_at_;  // When each node's page last closed (GetTickCount64).
#if RED_CEF_NAVIGATION_STATE
  // Session history of pages unloaded to free memory, by node: the node's URL
  // when it unloaded and the engine's saved state (back/forward, scroll, forms).
  // Reopening the node with the same URL restores it (EnsurePage, OnCreated).
  // A tab in reader mode keeps its articles too (reader/reader_mode.h).
  struct DiscardedPage {
    std::string url;     // The page's address (PageAddress).
    std::string reader;  // The reader page it showed, if any.
    CefRefPtr<CefBinaryValue> state;
    ReaderStore::Articles articles;
  };
  std::map<std::string, DiscardedPage> discarded_;
  std::map<std::string, DiscardedPage> restoring_;
#endif
  void ExpirePreload(const std::string& id);
  void KeepPreloadHidden(const std::string& id, int checks);
  // Closes a page loaded only by a hover. Unlike AutoArchiveUnload it does not
  // wait for UI editing or media: nobody has seen the page. Refuses (false)
  // only while another close or a tree change is in flight.
  void UnloadPreload(const std::string& id, std::function<void(bool)> done);
  std::set<std::string> moving_unloads_;
  std::set<std::string> detached_removals_;
  std::set<std::string> provisional_web_tabs_;
  std::map<std::string, std::function<void()>> tab_ready_;
  bool sending_little_page_ = false;
  std::vector<std::string> little_pending_;
  void DrainLittleSolLinks();
  std::map<std::string, std::string> next_urls_;
  std::set<int> loaded_;
  std::set<int> crashed_;
  std::map<int, std::string> last_urls_;
  std::map<std::string, std::pair<bool, Reply>> closing_;
  std::set<std::string> archiving_;  // Archive commit in flight after the page closed.
  std::map<std::string,std::function<void(bool)>> auto_closing_;
  std::map<std::string,std::function<void(bool)>> profile_closing_;
  bool profile_changing_ = false;
  std::set<int> auto_archive_media_;
  std::vector<std::string> recent_;
  RecentCycle recent_cycle_;
  unsigned long long recent_cycle_started_ = 0;
  TabThumbnails thumbnails_;
  void EndRecentCycle();
  void ShowRecentStrip();
  std::vector<PageCorners::SwitcherCard> SwitcherCards();
  bool strip_shown_ = false;  // This cycle has asked for its strip.
  struct ExternalUrl { std::string url; bool os_launch; };
  std::vector<ExternalUrl> external_pending_;
  bool external_opening_ = false;
  std::function<void(CefRefPtr<CefDictionaryValue>)> observer_;
  std::string error_, notice_;
  int notice_id_ = 0;
  double revision_ = 0;
  int new_tab_request_ = 0;
  int sidebar_request_ = 0;
  std::string sidebar_action_;
  int address_request_ = 0, opening_links_ = 0, pending_selections_ = 0;
  std::string selection_cursor_;
  std::string themed_space_;  // Space whose theme the shell shows.
  uint64_t theme_generation_=0;
  bool preserve_theme_preview_=false;
  std::string expanded_split_pane_;
  std::string link_peek_id_,link_peek_opener_,link_peek_url_;
  // Link sources: by page id once created ({url, initiator}), and by URL from
  // OpenPage until the page id exists.
  std::map<std::string, std::pair<std::string, std::string>> link_initiators_;
  std::map<std::string, std::string> link_initiator_by_url_;
  bool link_peek_closing_=false,link_peek_promoting_=false;
  // A Link Peek lives with its source tab: leaving the tab parks it (hidden,
  // page alive), returning shows it again. Source tab id -> parked preview.
  struct ParkedPeek { std::string id,url; int origin_x=0,origin_y=0; };
  std::map<std::string,ParkedPeek> parked_peeks_;
  std::set<std::string> closing_peeks_;  // Parked previews being closed.
  // Sidebar players: tabs shown (newest first), when each tab last played
  // sound, tabs dismissed until they play again, and each one's polled state.
  // time/duration are the track's (workspace/media_track.h), not the raw element's.
  struct MediaState { bool has=false,paused=true,video=false; double time=0,duration=0; std::string title,artist; unsigned long long polled=0;
    CefRefPtr<CefRegistration> observer; int browser=-1,query=0; MediaTrack track; SiteTrack site; bool site_player=false,session_only=false,session_position=false; };
  std::vector<std::string> media_nodes_;
  std::map<std::string,unsigned long long> media_heard_,media_started_;
  std::set<std::string> media_dismissed_,media_audible_;
  std::map<std::string,MediaState> media_;
  // The page's Media Session as Chromium sees it (engine patch 09), by browser id: whether it
  // handles previous/next track.
  // active/playing/title/artist: the session itself, for pages whose player is not in the
  // document (SoundCloud's <audio>); the sidebar player then shows from the session alone.
  // position: the session's position (engine patch 09, 160+), used over the element's when the
  // page publishes its own (media_track.h, PreferSessionPosition); seeks then go to the session.
  struct MediaSessionState { bool previous=false,next=false,active=false,playing=false; std::string title,artist; SessionPosition position; };
  std::map<int,MediaSessionState> media_sessions_;
  // Live Folders: one GitHub reader and its rows per browsing profile (one account each).
  struct LiveRows {
    std::optional<GitHubPulls::Answer> answer;
    std::set<std::string> shown, fresh;  // Keys shown last time; keys new to the user (bold).
    bool loading = false;
  };
  std::map<std::string,std::shared_ptr<GitHubPulls>> github_pulls_;
  std::map<std::string,LiveRows> live_rows_;
  std::string live_space_, live_profile_;
  std::set<std::string> live_known_, live_expanded_;  // Shown live folders; those expanded.
  bool media_polling_=false;
  std::function<void(bool)> link_peek_after_;
  // The layout being dragged (anchor, tree): shown at once, saved on release.
  std::optional<std::pair<std::string,SplitNode>> split_preview_;
  std::map<std::string,std::string> split_focus_;
  unsigned split_resize_generation_ = 0;
  bool split_resizing_ = false;
  std::string split_resize_anchor_;
  SplitNode split_resize_initial_;
  SplitDivider split_resize_divider_;
  // The layout a dragged divider points at, and when it last changed: the
  // website windows resize once the pointer rests (kSplitSettleMs) and on release.
  std::optional<SplitNode> split_drag_target_;
  unsigned long long split_drag_moved_ = 0;
  // A pane dragged by its header (split.beginMove): it stays a focus click
  // until the pointer travels; then a layout preview shows where it lands.
  struct SplitMove {
    std::string anchor, page; SplitNode initial; POINT start{}; bool moving = false;
    std::string key; std::optional<SplitNode> layout; bool linked = false;
    bool unsplit = false;  // Over the sidebar: the pane leaves the split.
  };
  std::optional<SplitMove> split_move_;
  unsigned split_move_generation_ = 0;
  std::shared_ptr<struct SplitMoveVisual> split_move_visual_;
  void MoveSplitTick(unsigned generation);
  bool ready_ = false, stopped_ = false;
  bool native_page_activation_pending_ = false;
  bool startup_applied_ = false;
  bool shutting_down_ = false;
  int closing_commits_ = 0;
  int pending_commands_ = 0;
  std::map<std::string, std::string> saving_urls_;
  struct PageTitle {
    std::string url, text;
    bool operator==(const PageTitle&) const = default;
  };
  std::map<std::string, PageTitle> page_titles_;
  std::map<std::string, PageTitle> pending_titles_;  // Titles observed at saved destinations.
  std::set<std::string> saving_titles_;
};
}  // namespace red
