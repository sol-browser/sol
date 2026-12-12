#pragma once

#include "history/favicon_key.h"
#include "include/cef_parser.h"

namespace red {
inline std::string FaviconKeyForCefUrl(const CefString& url) {
  CefURLParts p;
  if (!CefParseURL(url, p)) return {};
  return FaviconKey(CefString(&p.host).ToString(), CefString(&p.scheme).ToString(),
                    CefString(&p.port).ToString(), CefString(&p.path).ToString());
}
}  // namespace red
