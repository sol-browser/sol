#include "navigation/link_formats.h"
#include <cstdio>
#include <cstdlib>

namespace {
int failures = 0;
void Expect(const std::string& got, const std::string& want) {
  if (got != want) { std::printf("got:  %s\nwant: %s\n", got.c_str(), want.c_str()); ++failures; }
}
std::string Part(const std::string& html, const std::string& from, const std::string& to) {
  const auto offset = [&](const std::string& name) { return static_cast<size_t>(std::atoi(html.c_str() + html.find(name + ":") + name.size() + 1)); };
  return html.substr(offset(from), offset(to) - offset(from));
}
}

int main() {
  const std::string site = "https://example.com";
  Expect(red::MarkdownLink("Guide", site + "/a?id=1"), "[Guide](" + site + "/a?id=1)");
  Expect(red::MarkdownLink("  Two\n\tlines  here ", site), "[Two lines here](" + site + ")");
  Expect(red::MarkdownLink("", site), "[" + site + "](" + site + ")");
  Expect(red::MarkdownLink(" \r\n", site), "[" + site + "](" + site + ")");
  Expect(red::MarkdownLink("a](https://evil.example) [b", site), "[a\\](https://evil.example) \\[b](" + site + ")");
  Expect(red::MarkdownLink("\\ *x* _y_ `z` <img>", site), "[\\\\ \\*x\\* \\_y\\_ \\`z\\` \\<img>](" + site + ")");
  Expect(red::MarkdownLink("Sol", site + "/Sol_(star)"), "[Sol](" + site + "/Sol_%28star%29)");
  Expect(red::MarkdownLink("\xD0\xA1\xD0\xBE\xD0\xBD\xD1\x86\xD0\xB5", site), "[\xD0\xA1\xD0\xBE\xD0\xBD\xD1\x86\xD0\xB5](" + site + ")");

  const auto rich = red::RichLink("\xD0\xA1 <b>\"x\"</b> & co", site + "/?a=1&b=\"2\"");
  const std::string link = "<a href=\"" + site + "/?a=1&amp;b=&quot;2&quot;\">\xD0\xA1 &lt;b&gt;&quot;x&quot;&lt;/b&gt; &amp; co</a>";
  Expect(Part(rich, "StartFragment", "EndFragment"), link);
  Expect(Part(rich, "StartHTML", "EndHTML"), "<html><body><!--StartFragment-->" + link + "<!--EndFragment--></body></html>");
  Expect(rich.substr(0, 13), "Version:0.9\r\n");
  if (failures) return 1;
  std::puts("link_formats ok");
  return 0;
}
