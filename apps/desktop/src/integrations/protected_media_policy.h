#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace red::protected_media_detail {
// Spotify redirects its own login links in the top frame. Never share this
// exception with the other services, the player script or the ECS helper.
struct SpotifySignIn {
  static constexpr std::string_view accounts = "accounts.spotify.com";
  static constexpr std::string_view google = "accounts.google.com";
  static constexpr std::string_view facebook = "www.facebook.com";
  static constexpr std::string_view apple = "appleid.apple.com";

  static constexpr bool Provider(std::string_view host) {
    return host == google || host == facebook || host == apple;
  }
  static constexpr std::string_view Destination(std::string_view path) {
    // /login/google, /en/login/google and /uk-UA/login/google.
    if (!path.starts_with("/login/") && path.starts_with('/')) {
      const auto end = path.find('/', 1);
      if (end != 3 && end != 6) return {};
      for (std::size_t i = 1; i < end; ++i) {
        const char c = path[i];
        if (i == 3 ? c != '-' : !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return {};
      }
      path.remove_prefix(end);
    }
    if (path == "/login/google") return google;
    if (path == "/login/facebook") return facebook;
    if (path == "/login/apple") return apple;
    return {};
  }

  void OnServiceNavigation(uint64_t id, std::string_view path, bool direct_click, bool redirect,
                           std::string_view host, std::string_view current_host) {
    if (following_) return;  // A redirect via Spotify can still lead back to the provider.
    // Keep the original user gesture through intermediate Spotify redirects.
    // Once the provider returns to Spotify the exception ends.
    if (!expected.empty() && redirect && navigation == id && host == accounts && current_host == accounts) return;
    expected = direct_click ? Destination(path) : std::string_view{};
    navigation = id;
  }

  // The caller supplies a canonical HTTPS host, or an empty string for any
  // other address. Only the provider chosen by the original click can begin
  // the flow. Later documents follow the same WebView2 tab until it returns.
  bool Accept(std::string_view host, uint64_t id, bool redirect, std::string_view current_host) {
    if (host.empty()) return false;
    if (following_) return true;
    if (host != expected || !redirect || navigation != id || current_host != accounts) return false;
    following_ = true;
    return true;
  }
  bool Following() const { return following_; }
  void CommittedServicePage() { if (following_) *this = {}; }

 private:
  std::string_view expected;
  uint64_t navigation = 0;
  bool following_ = false;
};

// A redirect shares its NavigationId. A superseded load may complete after its
// successor starts. Cancellation leaves the previously displayed document alive.
struct Navigation {
  std::optional<uint64_t> pending;
  bool ready = false;
  bool previous_ready = false;

  bool Start(uint64_t id) {
    if (pending == id) return false;
    if (!pending) previous_ready = ready;
    pending = id;
    ready = false;
    return true;
  }
  bool Parsed(uint64_t id) {
    if (pending != id) return false;
    ready = true;
    return true;
  }
  bool Complete(uint64_t id, bool success, bool canceled) {
    if (pending != id) return false;
    pending.reset();
    ready = success || (canceled && previous_ready);
    return true;
  }
};

constexpr bool OpenExternal(bool user_initiated, bool redirected, std::size_t length) {
  return user_initiated && !redirected && length > 0 && length <= 4096;
}

// Zero disables periodic CDP work. Audio and visibility changes still wake it.
constexpr uint64_t SampleInterval(bool visible, bool audible, bool has_media, bool playing) {
  if (audible || playing) return 1000;
  if (has_media) return 5000;
  return visible ? 1000 : 0;
}
}  // namespace red::protected_media_detail
