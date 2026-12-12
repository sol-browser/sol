#include "navigation/development_page.h"

#include <cstdio>

#include <map>

// The shell consumes native decisions and never grants developer mode itself.
int main() {
  int failures = 0;
  auto check = [&](bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", description); ++failures; }
  };
  for (const char* host : {"localhost", "[::1]", "127.0.0.1"})
    check(red::IsDevelopmentHost(host), host);
  for (const char* host : {"app.localhost", "0.0.0.0", "127.0.0.2", "shop.test", "a.b.localhost",
                           "", "localhost.com", "notlocalhost", ".localhost", "x..localhost", "test", ".test",
                           "example.com", "test.com", "127.0.0", "127.0.0.1.5", "127.0.0.256", "127.00.0.1",
                           "128.0.0.1", "1270.0.0.1", "[::2]", "192.168.1.10", "10.0.0.1", "localhost."})
    check(!red::IsDevelopmentHost(host), host);
  const std::map<std::string, bool> choices{{"http://localhost:3000", false}, {"app.test", true}, {"https://app.test", false}};
  check(!red::DevelopmentEnabled(choices, "localhost", "http://localhost:3000"), "opt out");
  check(red::DevelopmentEnabled(choices, "localhost", "https://localhost:3000"), "other scheme");
  check(red::DevelopmentEnabled(choices, "localhost", "http://localhost:3001"), "other port");
  check(red::DevelopmentEnabled(choices, "app.test", "http://app.test"), "legacy host");
  check(!red::DevelopmentEnabled(choices, "app.test", "https://app.test"), "origin overrides host");
  if (!failures) std::puts("development_page: all checks passed");
  return failures ? 1 : 0;
}
