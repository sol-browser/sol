# Third-party software and assets

Sol's own source code is licensed under the [Mozilla Public License 2.0](LICENSE).
It builds on and ships the following, each under its own license:

| Component | Use | License |
|---|---|---|
| [Chromium Embedded Framework](https://bitbucket.org/chromiumembedded/cef) (Sol's fork, pinned in `cmake/cef.lock.json`) | browser engine | BSD-3-Clause; Sol ships `licenses/CEF-LICENSE.txt` |
| [Zen Browser](https://github.com/zen-browser/desktop) (`nsZenBoostsColorFilter.cpp`) | the tint of a Boost, ported into the engine (`dark_mode_tint_filter.cc` in Sol's CEF fork, patch `red_23_page_colors`) | MPL-2.0; the source is in the [public fork](https://github.com/sol-browser/cef) |
| [Chromium](https://www.chromium.org/) (inside CEF) | browser engine | BSD-3-Clause and the licenses listed in `licenses/Chromium-CREDITS.html` |
| [React](https://react.dev/), [Vite](https://vite.dev/), [lucide-react](https://lucide.dev/) and the other npm packages in `apps/browser-ui/package.json` | browser interface | MIT / ISC (see each package) |
| [Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons) (filled path data from `@fluentui/svg-icons`, generated into `apps/browser-ui/src/folder-icon-paths.ts`) | folder glyphs | MIT; Sol ships `ui/licenses/fluentui-system-icons.txt` |
| [GitHub Octicons](https://github.com/primer/octicons) (`mark-github-16` path in `apps/browser-ui/src/FolderGlyph.tsx`) | the GitHub Live Folder's glyph | MIT; Sol ships `ui/licenses/octicons.txt` |
| [React Intl and FormatJS](https://formatjs.github.io/) (pinned in `apps/browser-ui/package-lock.json`) | interface localization and ICU message formatting | BSD-3-Clause and MIT (see `ui/LICENSES.md`) |
| [Mozilla Readability](https://github.com/mozilla/readability) 0.6.0 and [DOMPurify](https://github.com/cure53/DOMPurify) 3.5.1 (pinned in `apps/browser-ui/package-lock.json`, bundled into `ui/reader/extract.js`) | reader mode: article extraction and sanitizing (docs/reader-mode.md) | Apache-2.0; DOMPurify MPL-2.0 or Apache-2.0 (Sol uses Apache-2.0). Sol ships `ui/licenses/mozilla-readability.txt` and `ui/licenses/dompurify.txt` |
| [Velopack](https://velopack.io/) (pinned in `cmake/velopack.lock.json`) | Windows setup and updates (`Update.exe`, `velopack_libc.dll`) | MIT; Sol ships `licenses/Velopack-LICENSE.txt` |
| [Microsoft WebView2 SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2) 1.0.4258.31 (pinned in `cmake/webview2.lock.json`; the static loader is linked into Sol) | protected tabs for Spotify, Netflix and other DRM services, shown with the WebView2 Runtime that is part of Windows | BSD-3-Clause; Sol ships `licenses/WebView2-SDK-LICENSE.txt` |
| [Monocypher](https://monocypher.org/) 4.0.2 (pinned in `cmake/monocypher.lock.json`) | sync encryption: Argon2id key derivation and XChaCha20-Poly1305 | BSD-2-Clause or CC0-1.0 (Sol uses it under CC0-1.0) |
| [Zstandard](https://github.com/facebook/zstd) 1.5.7 (pinned in `cmake/zstd.lock.json`) | compresses sync files | BSD-3-Clause (dual-licensed with GPL-2.0; Sol uses BSD-3-Clause); the installer ships it as `licenses/zstd-LICENSE.txt` |
| [uBlock Origin](https://github.com/gorhill/uBlock) 1.77.4, official Chromium release (pinned in `cmake/ublock.lock.json`) | built-in ad and tracker blocking (`extensions/ublock`, loaded by the engine as a component extension; docs/ublock-origin.md) | GPL-3.0-or-later. The installer ships `licenses/uBlock-Origin-LICENSE.txt`. The component builds from the [source for 1.77.4](https://github.com/gorhill/uBlock/tree/1.77.4) with the official manifest key from the lock and the [Sol patch](cmake/ublock-early-cache.patch) (early filter cache; malware and phishing list URLs from upstream's later catalog). |
| [bergamot-translator](https://github.com/browsermt/bergamot-translator) 0.4.9, WASM build from npm (pinned in `cmake/translation-engine.lock.json`) | on-device page translation (`translator/bergamot`) | MPL-2.0; see `licenses/translation/` for notices and the [source revision published with the npm package](https://github.com/jelmervdl/bergamot-translator/tree/8cc5d0495479c9ec56eafafd6bcd7fb5b929ca98) |
| [ELD](https://github.com/nitotm/efficient-language-detector-js) 2.1.1 (pinned in `cmake/translation-engine.lock.json`) | detects the language of page text (`translator/eld`) | Apache-2.0; Sol ships `translator/eld/LICENSE` |
| [Firefox Translations models](https://github.com/mozilla/translations) (catalog in `apps/desktop/src/translation/model_catalog.inc`) | translation models, downloaded on demand from Mozilla's public bucket, not shipped | MPL-2.0 |
| [Service favicons and sources](apps/browser-ui/src/site-icons/README.md) | first-run choices and offline sidebar icons | trademarks of their respective owners, used to identify linked sites |
| `icons/google-logo.png` | marks Google search in the address suggestions | Google trademark, used to name the search provider; source in `icons/google-logo-source.md` |

The Sol name and logo (`icons/logo_sol.svg` and the icons generated from it) are
the project's marks; the MPL covers the code, not the right to present a
modified build as the official Sol.
