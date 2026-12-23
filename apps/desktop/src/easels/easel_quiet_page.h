#pragma once
#include <string>
#include <vector>
#include "include/cef_client.h"
#include "trust_policy.h"

namespace red {
// A website in a page without a window, for the cards of an Easel. It can load web addresses and nothing more:
// no permission prompts, dialogs, downloads, client certificates or popups. Derived classes add what they need.
class EaselQuietPage : public CefClient, public CefRenderHandler, public CefLifeSpanHandler, public CefLoadHandler,
                       public CefDisplayHandler, public CefRequestHandler, public CefJSDialogHandler,
                       public CefPermissionHandler, public CefDownloadHandler, public CefDialogHandler {
 public:
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefDialogHandler> GetDialogHandler() override { return this; }

  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool, bool) override {
    return frame->IsMain() && !HasWebScheme(request->GetURL().ToString());
  }
  bool OnSelectClientCertificate(CefRefPtr<CefBrowser>, bool, const CefString&, int, const X509CertificateList&,
      CefRefPtr<CefSelectClientCertificateCallback> callback) override { callback->Select(nullptr); return true; }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
      cef_window_open_disposition_t, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override { return true; }
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&, cef_window_open_disposition_t, bool) override { return true; }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override { return false; }
  bool OnFileDialog(CefRefPtr<CefBrowser>, FileDialogMode, const CefString&, const CefString&, const std::vector<CefString>&,
      const std::vector<CefString>&, const std::vector<CefString>&, CefRefPtr<CefFileDialogCallback> callback) override { callback->Cancel(); return true; }
  bool OnJSDialog(CefRefPtr<CefBrowser>, const CefString&, JSDialogType, const CefString&, const CefString&,
      CefRefPtr<CefJSDialogCallback>, bool& suppress) override { suppress = true; return false; }
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>, const CefString&, bool, CefRefPtr<CefJSDialogCallback> callback) override { callback->Continue(true, ""); return true; }
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&, uint32_t,
      CefRefPtr<CefMediaAccessCallback> callback) override { callback->Cancel(); return true; }
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString&, uint32_t,
      CefRefPtr<CefPermissionPromptCallback> callback) override { callback->Continue(CEF_PERMISSION_RESULT_DENY); return true; }
};
}  // namespace red
