#pragma once
#include <cstdio>
#include <string>
#include <string_view>
#include "reader/reader_page.h"

namespace red {
// "Copy as Markdown" and "Copy as Rich Link": a page's title that links to its address. The title comes from
// the website, so both formats treat it as text: it can never end the link early or add markup of its own.

// One line without control characters or repeated spaces; the address when nothing is left.
inline std::string LinkTitle(std::string_view title, std::string_view url) {
  std::string line;
  for (const char c : title) {
    if (static_cast<unsigned char>(c) <= 32 || c == 127) {
      if (!line.empty() && line.back() != ' ') line += ' ';
    } else {
      line += c;
    }
  }
  if (!line.empty() && line.back() == ' ') line.pop_back();
  return line.empty() ? std::string(url) : line;
}

inline std::string MarkdownLink(std::string_view title, std::string_view url) {
  constexpr std::string_view special = "\\[]`*_<";
  std::string out = "[";
  for (const char c : LinkTitle(title, url)) {
    if (special.find(c) != std::string_view::npos) out += '\\';
    out += c;
  }
  out += "](";
  for (const char c : url) {
    switch (c) {  // Would end the address; the percent form opens the same page.
      case '(': out += "%28"; break;
      case ')': out += "%29"; break;
      case '<': out += "%3C"; break;
      case '>': out += "%3E"; break;
      case ' ': out += "%20"; break;
      default: out += c;
    }
  }
  return out + ')';
}

// Windows' "HTML Format": a header with byte offsets into the UTF-8 text, then the link.
inline std::string RichLink(std::string_view title, std::string_view url) {
  const std::string link = "<a href=\"" + HtmlEscape(url) + "\">" + HtmlEscape(LinkTitle(title, url)) + "</a>";
  constexpr std::string_view before = "<html><body><!--StartFragment-->", after = "<!--EndFragment--></body></html>";
  char header[128];
  const auto write = [&](size_t html, size_t start, size_t end, size_t finish) {
    return static_cast<size_t>(std::snprintf(header, sizeof(header),
        "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n", html, finish, start, end));
  };
  const size_t html = write(0, 0, 0, 0), start = html + before.size(), end = start + link.size();
  write(html, start, end, end + after.size());
  return header + std::string(before) + link + std::string(after);
}
}  // namespace red
