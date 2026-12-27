#pragma once
#include <functional>
#include <optional>
#include <string>
#include "app/state.h"
#include "include/cef_resource_request_handler.h"
#include "reader/reader_page.h"

namespace red {
// Reader mode (docs/reader-mode.md): Mozilla Readability and DOMPurify (ui/reader/extract.js) run in an
// isolated world that Sol creates in the page through the DevTools protocol; the article comes back
// to native code only, and the tab navigates to its reader page (reader/reader_page.h). The source
// page is the previous history entry, so leaving reader mode goes back to it.
ReaderStore& Readers();
// A tab closed: its articles and DevTools observer go (UI thread).
void ForgetReaderBrowser(int browser);
// The active page: enter reader mode, or leave it when the page is already a reader page.
// Shows a toast when the page has no article.
void ToggleReaderMode(const std::shared_ptr<State>& state);
// Reader settings changed (Site controls): new reader pages use them, and the active page, when it
// is a reader page, changes at once.
void ApplyReaderSettings(const std::shared_ptr<State>& state, const ReaderSettings& settings);
// The gear on |browser|'s reader page was clicked (its link, caught in OnBeforeBrowse): the reader
// settings popover opens at the gear. Nothing happens unless |browser| is the active tab and shows
// its own reader page.
void OpenReaderSettings(const std::shared_ptr<State>& state, int browser);
// Applies |settings|, then saves them in Preferences; |done| gets "" or the failure.
void ChangeReaderSettings(const std::shared_ptr<State>& state, const ReaderSettings& settings,
                          std::function<void(const std::string&)> done);
// A page of |browser| committed |url| (OnAddressChange): its own reader page gets a transparent base
// background, so the Sol theme shows Sol's window through it; any other page gets the default back.
void UpdateReaderBackground(CefRefPtr<CefBrowser> browser, const std::string& url);
// The address the reader page shows in the address bar: its source page.
std::optional<std::string> ReaderSourceUrl(CefRefPtr<CefBrowser> browser);
// The address |browser|'s page has for the person: its main frame's, or for a reader page its
// article's ("" when that article is gone). Whatever saves, copies or shows a tab's address uses
// this: a reader address means nothing outside the tab that opened it.
std::string PageAddress(CefRefPtr<CefBrowser> browser);
// The reader page for a navigation of |browser| to |url|, only in the tab it was made for; null for
// any other request (IO thread).
CefRefPtr<CefResourceRequestHandler> ReaderResource(CefRefPtr<CefBrowser> browser, const std::string& url);
}  // namespace red
