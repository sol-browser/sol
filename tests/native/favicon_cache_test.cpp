#include "history/favicon_cache.h"
#include "history/favicon_request.h"
#include <cstdio>

int main() {
  int failures = 0;
  auto check = [&](bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "%s\n", description); ++failures; }
  };
  red::FaviconCache cache;
  check(!cache.Url("example.com"), "no icon, no URL");
  cache.StartDocument(1, "example.com");
  cache.StartDocument(2, "example.com");
  auto result = cache.Complete(1, *cache.Begin(1, "a"), "example.com", "png-a");
  check(result.changed && result.seeded, "first document icon seeds the site fallback");
  const auto fallback = cache.Url("example.com");
  check(fallback == "sol://ui/favicon/example.com/v1", "URL names the version");
  check(!cache.PageUrl(2), "a site fallback learned later does not repaint another document");
  result = cache.Complete(2, *cache.Begin(2, "a"), "example.com", "png-a");
  check(result.changed && !result.seeded && cache.PageUrl(2) == fallback, "identical images share one URL");
  result = cache.Complete(1, *cache.Begin(1, "b"), "example.com", "png-b");
  check(result.changed && !result.seeded && cache.PageUrl(1) == "sol://ui/favicon/example.com/v2", "a changed icon gets a new version");
  check(cache.PageUrl(2) == fallback && cache.Url("example.com") == fallback, "another document and the site default stay independent");
  check(cache.PngForPath("/favicon/example.com/v1") == "png-a" && cache.PngForPath("/favicon/example.com/v2") == "png-b",
        "the resource serves the version named by the URL");
  check(!cache.PngForPath("/favicon/example.com/v3") && !cache.PngForPath("/favicon/example.com/v01") &&
        !cache.PngForPath("/favicon/example.com/v1/extra"), "unknown and malformed versions do not fall back");
  check(!cache.Seed("example.com", "png-c"), "a later cache restore does not replace the site fallback");
  const auto stale = cache.Begin(1, "pending");
  cache.StartDocument(1, "example.com");
  check(cache.PageUrl(1) == fallback && !cache.Complete(1, *stale, "example.com", "wrong").changed,
        "a new document restores its own fallback and rejects the previous download");
  check(!cache.PngForPath("/favicon/example.com/v2"), "an unreferenced version never serves the latest bytes");
  cache.ForgetPage(2);
  check(!cache.PageUrl(2) && cache.Url("example.com") == fallback, "closing a tab releases its selection but keeps the fallback");
  {
    // A site that changes its icon (X's notification dot): the icon its page showed last
    // becomes the site icon when the page closes, so an unloaded tab does not go back.
    red::FaviconCache x;
    x.Seed("x.com", "dot-icon");
    const auto old_icon = x.Url("x.com");
    x.StartDocument(20, "x.com");
    check(x.PageUrl(20) == old_icon, "a new page starts with the saved site icon");
    check(!x.ForgetPage(20) && x.Url("x.com") == old_icon, "a page that loaded no icon of its own changes nothing");
    x.StartDocument(21, "x.com");
    x.Complete(21, *x.Begin(21, "x.ico"), "x.com", "plain-icon");
    check(x.Url("x.com") == old_icon, "while the page is open, saved entries keep the site icon");
    const auto promoted = x.ForgetPage(21, "entry-x", "https://x.com/home");
    check(promoted && promoted->key == "x.com" && promoted->png == "plain-icon", "closing the page returns its icon to save");
    check(x.Url("x.com") && x.Url("x.com") != old_icon && x.PngForPath(x.Url("x.com")->substr(std::string("sol://ui").size())) == std::optional<std::string>("plain-icon"),
          "the closed page's last icon is the site icon now");
    x.StartDocument(22, "x.com");
    x.Complete(22, *x.Begin(22, "x.ico"), "x.com", "plain-icon");
    check(!x.ForgetPage(22), "the same icon again needs no save");
    x.StartDocument(23, "x.com");
    x.Complete(23, *x.Begin(23, "x.ico"), "x.com", "dot-icon");
    x.StartDocument(23, "example.org");
    check(!x.ForgetPage(23) && x.PngForPath(x.Url("x.com")->substr(std::string("sol://ui").size())) == std::optional<std::string>("plain-icon"),
          "an icon from the page's previous document is not promoted");
  }
  red::FaviconRequest request;
  auto first=request.Begin("https://example.com/icon.svg");
  check(first.has_value(),"first candidate starts a request");
  check(!request.Begin("https://example.com/icon.svg"),"duplicate while downloading is coalesced");
  request.NewDocument();
  auto next=request.Begin("https://example.com/icon.svg");
  check(next.has_value() && !request.Complete(*first),"reload allows same URL and rejects old document callback");
  check(request.Complete(*next),"current callback accepted");
  check(!request.Complete(*next),"callback accepted only once");
  check(!request.Begin("https://example.com/icon.svg"),"repeated resize cannot refetch completed icon");
  auto changed=request.Begin("https://example.com/badge.svg");
  check(changed.has_value(),"site changing icon still downloads");
  auto reverted=request.Begin("https://example.com/icon.svg");
  check(reverted.has_value() && !request.Complete(*changed),"latest icon selection wins a callback race");
  check(!request.Begin(""),"empty URL rejected");
  red::FaviconCache second_profile;
  second_profile.Seed("example.com","different-profile-icon");
  const auto other_icon = second_profile.Url("example.com");
  check(other_icon && other_icon != fallback, "same-host icons in different profiles have distinct resource URLs");
  check(other_icon && !cache.PngForPath(other_icon->substr(std::string("sol://ui").size())),
        "another profile's icon URL never resolves to this profile's bytes");
  const auto vite = red::FaviconKey("localhost", "http", "5173");
  const auto local = red::FaviconKey("localhost", "http", "3000");
  const auto secure = red::FaviconKey("localhost", "https", "3000");
  cache.Seed("localhost", "stale-sol-icon");
  cache.Seed(vite, "sol-development-icon");
  cache.StartDocument(3, local);
  check(!cache.PageUrl(3) && !cache.Url(local), "a different local port never inherits a legacy or another origin's icon");
  cache.Complete(3, *cache.Begin(3, "local-favicon"), local, "local-icon");
  check(cache.PageUrl(3) == cache.Url(local) && !cache.Url(secure), "the live favicon is cached for its exact local origin");
  check(red::FaviconKey("localhost", "http", "") == red::FaviconKey("localhost", "http", "80") &&
        red::FaviconKey("[::1]", "https", "") == "loopback:https:ipv6:443", "canonical local default ports and IPv6");
  // Several apps on one host: other ports and IP addresses get one icon per origin.
  check(red::FaviconKey("10.10.10.10", "http", "8080") == "origin:http:10.10.10.10:8080" &&
        red::FaviconKey("10.10.10.10", "http", "9000") == "origin:http:10.10.10.10:9000" &&
        red::FaviconKey("10.10.10.10", "https", "") == "origin:https:10.10.10.10:443" &&
        red::FaviconKey("Intranet.Example", "https", "8443") == "origin:https:intranet.example:8443" &&
        red::FaviconKey("example.com", "https", "") == "example.com" && red::FaviconKey("example.com", "http", "80") == "example.com",
        "IP addresses and non-default ports are keyed by origin; ordinary sites by host");
  check(red::IsIpv4Literal("10.10.10.10") && red::IsIpv4Literal("255.0.0.1") && !red::IsIpv4Literal("256.1.1.1") &&
        !red::IsIpv4Literal("1.2.3") && !red::IsIpv4Literal("1.2.3.4.5") && !red::IsIpv4Literal("1.2.3.") &&
        !red::IsIpv4Literal("10.example.com") && !red::IsIpv4Literal(""), "IPv4 literals");
  {
    // The first app on 10.10.10.10 no longer seeds the icon of the others.
    red::FaviconCache vpn;
    const auto jira = red::FaviconKey("10.10.10.10", "http", "8080"), wiki = red::FaviconKey("10.10.10.10", "http", "9000");
    vpn.StartDocument(10, jira); vpn.Complete(10, *vpn.Begin(10, "jira.ico"), jira, "jira-icon");
    vpn.StartDocument(11, wiki);
    check(!vpn.PageUrl(11) && !vpn.Url(wiki), "another port on the same address starts without the first app's icon");
    vpn.Complete(11, *vpn.Begin(11, "wiki.ico"), wiki, "wiki-icon");
    check(vpn.Url(wiki) && vpn.Url(wiki) != vpn.Url(jira), "each port keeps its own icon");
    // A closed tab shows what its page showed, while its address is unchanged.
    const auto page = vpn.PageUrl(11);
    vpn.ForgetPage(11, "entry-wiki", "http://10.10.10.10:9000/");
    check(vpn.EntryUrl("entry-wiki", "http://10.10.10.10:9000/") == page && page &&
          vpn.PngForPath(page->substr(std::string("sol://ui").size())) == std::optional<std::string>("wiki-icon"),
          "a closed entry keeps its page's icon and bytes");
    check(!vpn.EntryUrl("entry-wiki", "http://10.10.10.10:9000/other") && !vpn.EntryUrl("other-entry", "http://10.10.10.10:9000/"),
          "only for that entry at that address");
    vpn.ForgetEntry("entry-wiki");
    check(!vpn.EntryUrl("entry-wiki", "http://10.10.10.10:9000/"), "a forgotten entry falls back to the site icon");
  }
  const auto sheets = red::FaviconKey("docs.google.com", "https", "", "/spreadsheets/d/sample/edit");
  const auto forms = red::FaviconKey("docs.google.com", "https", "", "/forms/u/1/d/sample/edit");
  const auto docs = red::FaviconKey("docs.google.com", "https", "", "/a/org.example/document/d/sample/edit");
  check(sheets == "google:spreadsheets" && forms == "google:forms" && docs == "google:document",
        "Google editor paths choose independent site icons");
  cache.Seed("docs.google.com", "old-shared-icon");
  cache.Seed(sheets, "sheet-icon");
  cache.StartDocument(4, forms);
  check(!cache.PageUrl(4) && !cache.Url(docs), "Docs and Forms do not inherit the first icon for docs.google.com");
  cache.Complete(4, *cache.Begin(4, "forms-favicon"), forms, "form-icon");
  check(cache.PageUrl(4) == cache.Url(forms) && cache.PageUrl(4) != cache.Url(sheets),
        "a site's real icon is available as fallback for that editor only");
  return failures ? 1 : 0;
}
