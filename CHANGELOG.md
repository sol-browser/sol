# Changelog

<!--
How to write a release (the website changelog is built from this file):

## <version> — <YYYY-MM-DD>

One short line that sums up the release. Optional; the website shows it as the headline.

- **Feature:** what it does now, in one or two sentences.
- **Security fix:** what was wrong and what Sol does now. Gets a Security label.

### Fixes

- **Area:** what works now.

New things first, smaller fixes under "### Fixes". Describe the result for the user, not the code.
-->

## 0.19.2 — 2027-01-01

Toolbar hints, and quieter private windows.

- **Toolbar hints:** point at a toolbar button to see what it does.

### Fixes

- Private windows no longer send what you type in the command bar to Google
  for search suggestions.
- In a Boost's Zap and Focus, clicking a numbered button takes that pick back.

## 0.19.1 — 2026-12-28

Fixes for tabs moved to a new window and for Link Peek.

### Fixes

- Fixed an edge case where a tab moved to a new window ignored clicks and
  typing.
- Fixed an edge case where a tab opened in the background from Link Peek
  showed around the preview.
- Fixed an edge case where closing another tab also closed Link Peek.

## 0.19.0 — 2026-12-27

New Settings, and dark mode without the white flash.

- **Settings:** a new look and a search that finds any setting.
- **Tab volume:** right-click a tab that plays sound to change its volume.
- **Keep loaded:** right-click a tab and Sol will never unload or archive it
  on its own.
- **Copy as Markdown and Copy as Rich Link:** two more ways to copy a page's
  address, in the menu of the copy link button.
- **Chromium update:** Sol's engine moves to Chromium 160.0.8195.45 with its
  security fixes.

### Fixes

- A Boost's dark mode no longer flashes white while a page loads.
- A tab left in reader mode opens its article again after it was unloaded.
- An extension's popup no longer closes right after you open it while site
  controls are open.
- "Create QR code" in the page menu works.
- Switching away from a local site no longer flickers or jumps back to it.

## 0.18.0 — 2026-12-23

Easels, better Boosts, and textures for your Spaces.

- **Easels:** boards for sketches, notes, pictures and links. Add a part of
  any web page as a card that keeps itself up to date, or make it live and
  use the page right on the board. Click + at the bottom of the sidebar →
  New Easel; your boards are in Library → Easels.
- **Boosts:** better and easier to use, with a reworked editor, Zap and dark
  mode. A site can now have several Boosts, and all of them are in Library →
  Boosts.
- **Textures for Spaces:** materials such as linen and paper, and pictures
  such as Cosmos and Dunes, in the theme editor.
- **Google Calendar integration:** the saved tab shows when your next event
  starts, and you can join the meeting from the sidebar.
- **Figma integration:** polished, and now shows recent files from your
  account.
- **Notion integration:** added. Hover a saved Notion tab for your recent
  pages or to start a new one.
- **GitHub Live Folders:** hover a pull request to see its author, review
  status and checks.
- **Favorites at first start:** pick your sites while setting up Sol.
- **Ad blocker:** uBlock Origin 1.77.4.
- **Outlook Mail:** its preview is gone, as Outlook has no reliable way to
  read the inbox. A saved Outlook tab works as a regular tab.

### Fixes

- Tab and toolbar buttons no longer stay highlighted after the pointer
  leaves them.
- Favorites line up with the tabs below them.

## 0.17.0 — 2026-12-17

Reader mode, a volume for each site, and reworked extension popups.

- **Reader mode:** read an article as clean text with the Reader button in
  site controls.
- **Volume for each site:** a Volume slider in site controls.
- **Extension popups:** popups are reworked and now open at the size they
  have in Chrome. Drag a popup's edges to resize it, and pin it to keep it
  open while you work.

### Fixes

- Text in the command bar keeps its size after you change the display scale.
- An unloaded tab keeps its site icon.

## 0.16.0 — 2026-12-15

GitHub Live Folders, and Chromium 160 with its security fixes.

- **GitHub Live Folders:** your open pull requests in a folder that keeps
  itself up to date, using the GitHub account you are already signed in to.
  Right-click the sidebar → New GitHub Live Folder.
- **Chromium update:** Sol's engine moves to Chromium 160.0.8195.19, with
  the security fixes of Chrome 159 and 160.

### Fixes

- The sidebar's media player shows the track's length and position for
  players such as SoundCloud, and seeking uses the site's own controls.
- An extension without its own icon can be pinned to the toolbar and shows
  its first letter.
- Site icons behave better in some edge cases and when you unload a tab.

## 0.15.0 — 2026-12-13

Spotify without a download, and a developer mode for the sites you build.

- **Protected services without a download:** Spotify and other services that
  need protected playback now play with Microsoft Edge's engine, which is part
  of Windows. Nothing is downloaded: turn it on in Settings → Protected content
  or when Sol offers it. If you installed the Streaming DRM helper, Sol
  switches over automatically.
- **Developer mode:** local sites such as localhost and 127.0.0.1 get a
  toolbar above the page with the full address, Console, Network, Inspect,
  screenshots and Portrait shots on a gradient background. These pages reload
  without the cache and are never unloaded or archived. Site controls turn it
  on for any other site; Settings → Tabs turns it off.

### Fixes

- In Split View, each pane keeps its own DevTools open while you work in the
  other one.
- Local sites on different ports no longer share one icon.
- Google Docs, Sheets, Forms, Slides and Drawings each show their own icon,
  also in History, imported bookmarks and on your other PCs.

## 0.14.0 — 2026-12-07

The address bar in the sidebar, lighter menus and an engine security update.

- **Address bar in the sidebar:** Settings → Appearance → Address bar now offers
  a second layout without a top bar.
- **Lighter menus and command bar:** menus and the command bar work as before,
  but Sol now draws them itself instead of running each one as a separate web
  page. Opening a menu takes about 30% less memory.
- **Less memory in the background:** sites that look for cameras, such as
  WhatsApp, Discord and Meet, no longer keep Chrome's camera service running
  for the rest of the session (about 60 MB).
- **Deleting profiles:** Settings → Profiles now has Delete. You choose where
  the profile's Spaces and Favorites go; its data is removed the next time Sol
  starts.
- **Space shortcuts:** Settings → Keyboard lets you switch Spaces with
  Alt + 1…9 instead of Ctrl + 1…9.
- **Engine:** Chromium 158.0.8127.108 with its security fixes.

### Fixes

- The mini player shows the real length of the current track in YouTube
  Music and seeks within it, appears for SoundCloud too, and shows the site's
  icon instead of a tiny cover.
- Automatic picture-in-picture now opens for muted streams too, such as on
  Twitch.

## 0.13.0 — 2026-12-01

Downloads in the Library and an engine update.

- **Downloads in the Library:** a new Downloads section shows this session's
  downloads and everything you saved before, each with the file's own picture,
  as in File Explorer. Filter by type, search, retry a failed download or copy
  its link, and drag a file out to put it anywhere. Ctrl+J opens it.
- **Low memory:** when Windows runs low on memory, Sol unloads the tabs you
  used least recently. It keeps your tabs in the sidebar and leaves them alone
  if automatic unloading is set to Never.
- **Ad blocker:** no longer in Beta. Filters are kept between starts, so ads
  are blocked from the first page after Sol starts.
- **Local files:** PDFs, pictures and other files opened from your PC show a
  document mark in the sidebar and Library, and PDF, HTML, SVG and WebP files
  opened with Sol show Sol's file icons in File Explorer.
- **Engine:** Chromium 158.0.8127.89 with its security fixes. Sites that play
  sound through Web Audio can now play AAC audio, and Chrome's own "download
  started" animation no longer flies across the page.
- **Discord:** Sol now has a community server for news, questions and
  feedback. [Join the server](https://discord.gg/AFpKERyxvD).

### Fixes

- With the Library open, the window can be resized from its right edge again.
- A fullscreen page no longer flickers when a menu opens on another display.
- Switching tabs no longer hangs for a moment while Sol is saving your
  workspace.

## 0.12.1 — 2026-11-26

Reddit in the sidebar and a batch of fixes.

- **Reddit:** a pinned or favorite Reddit tab shows a dot when you have new
  notifications or unread chats, like WhatsApp and X. You can turn it off in
  Settings.

### Fixes

- Opening and closing the Library no longer leaves the page and its card out
  of step.
- Links that pass through a redirect, such as links in a YouTube description,
  open in Link Peek.
- Switching Spaces no longer opens tabs that only loaded because you pointed
  at them.
- Pointing at an unloaded tab while another app is in front no longer flashes
  Sol's taskbar button.
- A maximized window with an Acrylic or Mica background no longer paints a
  strip onto the next monitor.

## 0.12.0 — 2026-11-25

Folders with icons and clearer confirmations.

- **Folder icons:** folders take on their Space's color. Right-click a folder
  and choose Change icon… to give it an icon; search finds one by name.
- **Clearer confirmations:** deleting a Space or a folder now asks in a dialog
  over the window instead of inside the sidebar. The folder menu is shorter:
  drag folders to reorder them.

### Fixes

- Zooming a page with Ctrl+wheel or Ctrl+plus and minus shows the zoom level
  again, and the address bar shows it too.
- Bitwarden's Pop out and other extensions that resize their window no longer
  leave a narrow page over the sidebar.

## 0.11.0 — 2026-11-23

Netflix, Spotify and other streaming services in Sol tabs.

- **Streaming DRM (Experimental):** Netflix, Spotify, Disney+, HBO Max,
  Prime Video, Apple TV, Apple Music, Paramount+, Crunchyroll, Deezer and
  TIDAL now play in Sol tabs. It is off by default: turn it on in
  Settings > Streaming DRM, or when Sol offers it on one of these sites.
  Sol then downloads a separate component (about 160 MB) used only for
  these services. Saved passwords, passkeys, autofill and extensions are
  not available in those tabs.
- **Open files with Sol:** Sol can be the default app for the same files as
  other Chromium browsers: HTML, MHTML, SVG, WebP and PDF.

### Fixes

- Bitwarden and other extension popups no longer shrink to a narrow strip
  at 125% and 150% display scaling.
- Links that only download a file no longer leave an empty tab, and
  "Ask where to save each file" shows Save As for them. Little Sol closes
  when such a file finishes.
- Extensions that sign in to a proxy from their background worker can
  authenticate.
- Sol no longer adds a separate "Chromium" entry to Windows default apps,
  and removes one left by earlier versions.
- A recurring startup warning about extensions in Sol's own interface
  profile no longer appears.
- The floating sidebar's background lines up with Acrylic and Mica themes.
- Sidebar tooltips no longer stay on screen when the pointer moves into
  the page.
- While you create a Space, the mini-player steps aside; Favorites keep the
  right number of columns afterwards.
- A tab's speaker icon no longer shows through Library.
- The mini-player opens on hover or keyboard focus and closes again after
  a click.

## 0.10.1 — 2026-11-19

Library improvement

- **Library:** Move tabs and folders within and between Spaces.

### Fixes

- The floating sidebar matches the browser’s background on multi-color
  themes and has a subtle outline.
- Site settings and other popups finish their opening animation even
  when their contents change size.

## 0.10.0 — 2026-11-18

A Library for your Spaces, rules for where links open, and a calmer way to make a Space.

- **Library:** the button at the bottom of the sidebar opens Library, with
  three sections:
  - Spaces: every Space as a column in its own colour. Open, rename,
    re-theme or delete a Space from its column, drag columns to reorder them,
    and drag a tab into another Space. Library widens to fit your Spaces;
    arrows and the mouse wheel scroll to the rest.
  - Archive: closed tabs from all Spaces, grouped by day. Search them or
    pick a Space, and restore a tab with one click.
  - Routes: your link rules (see below), with search and a quick editor.
- **Air Traffic Control:** choose where links from other apps open. In
  Settings > Browser > Links or Library > Routes, add rules ("URL contains",
  "URL equals" or a regular expression) and send matching links to Little Sol,
  the most recent Space or a specific Space. Sol checks the rules from the top
  down, and a default covers every other link.
- **New Space, right in the sidebar:** making a Space now happens in the
  sidebar itself: name and icon, browsing profile and theme, then Create
  Space.

### Optimizations

- **Floating sidebar:** the first opening after Sol starts is about three
  times faster (317 → 96 ms with 150 saved tabs).

## 0.9.0 — 2026-11-18

A built-in ad blocker, a newer engine, and tabs that come back the way you left them.

- **Ad blocker (Beta):** Sol now blocks ads and trackers with uBlock Origin,
  built in. Manage it in Settings > Ad blocker:
  - choose filter lists and update them;
  - keep a list of sites where blocking is off;
  - add your own rules;
  - block from the very first page after Sol starts.

  The site panel shows how many requests were blocked on the page and turns
  blocking off for that site. Private windows use your ad blocker settings
  too.
- **Unloaded tabs keep their place:** when Sol frees memory from a tab you
  haven't used in a while, it now remembers its back and forward history,
  where you scrolled and what you typed into forms, and brings them back
  when you open the tab again.
- **Faster Pinned tabs and Favorites:** resting the pointer on an unloaded
  Pinned tab or Favorite starts loading it, so it opens faster. If you don't
  open it, it leaves memory again after 10 minutes. You can turn this off in
  Settings > Tabs.
- **Extensions in private windows:** right-click an extension in the site
  panel and choose "Allow in private windows". Only the extensions you allow
  run there.
- **Engine:** Sol now runs on Chromium 158.0.8127.18.

## 0.8.0 — 2026-11-16

Sync your Spaces and passwords between your PCs, through your own cloud folder.

- **Sync (Beta):** Sol keeps your Spaces, Pinned tabs, folders, Favorites,
  pinned splits and saved passwords the same on your PCs, through a folder
  that OneDrive, Dropbox or Google Drive already syncs. There is no Sol
  account: everything is encrypted with your sync passphrase before it leaves
  your PC, so your cloud only stores files it cannot read. Today tabs stay on
  each PC. Turn it on in Settings > Profiles & data > Sync, and Sol tells you
  when your cloud app is not running.
- **Little Sol:** you can change the global shortcut that opens Little Sol
  from any app in Settings.

### Fixes

- **Passwords:** "Passwords for This Page" in the main menu no longer closes
  Sol. It opens your saved passwords for that site.
- **Sidebar:** a tab no longer disappears from the sidebar for a moment when
  Sol frees its memory.
- **Command bar:** typing an address followed by a space now searches for it
  instead of opening the site, and a typed address also offers a search.

## 0.7.1 — 2026-11-16

A small update for extension popups and localized browser controls.

### Fixes

- **Extensions:** popups opened from the main menu now appear over the
  browser and stay open until you click away. Sol no longer shows a banner
  after installing an extension.
- **Localized controls:** fixed an issue that could affect the fullscreen
  hint, link copying and sharing, and Split View menus.

## 0.7.0 — 2026-11-15

On-device page translation and a new way to help bring Sol to your language.

- **Page translation:** Sol translates pages on your device with Bergamot,
  the open-source engine behind Firefox Translations. Use the globe to
  translate, choose another language, or show the original, and set your
  preferred translation language and the languages you already read in
  Settings > Languages.
- **Interface localization:** you can now choose Sol’s interface language in
  Settings > General. [Help bring Sol to your language on Weblate](https://translate.sol-browser.app/engage/sol-browser/).
- **Space names:** Space names are now optional.

### Fixes

- **Sidebar:** empty Favorites and Pinned take up no space and show a hint
  only when you drag a tab over their drop area. The dragged tab is more
  transparent, so you can see where it will land.
- **Address bar:** the address grows to fit the full domain whenever there
  is enough room in the toolbar.
- **Context menus:** long search labels are shortened so keyboard shortcuts
  stay visible.

## 0.6.0 — 2026-11-13

Little Sol: a quick look at any link in a small window of its own, from Sol or from any app.

- **Little Sol:** a compact window for a single page, like Arc's Little Arc.
  Links from chats and email open in it instead of piling up as tabs, and so
  does Ctrl+Alt+click on a link or Open link in Little Sol in the link menu.
  To keep the page, click Open in *Space*: it moves to that Space as it is,
  without reloading. Otherwise just close the window.
- **Ctrl+Alt+N from any app:** a command bar opens right away wherever you
  are. Type an address or a search, with Google's suggestions as in Sol's own
  command bar, and it opens in Little Sol.
- **Sol in the notification area:** while Ctrl+Alt+N is on, Sol keeps its icon
  in the notification area after you close its windows and starts there when
  you sign in to Windows. Only a small helper runs, using about 3 MB of memory,
  until you open Sol. Click the icon to open Sol, or right-click it for New
  Little Sol and Quit Sol.
- **Settings > Links:** turn Ctrl+Alt+N, Ctrl+Alt+click and Little Sol for
  links from other apps on or off.
- **New installs start with integrations off:** turn on the ones you want in
  Settings > Integrations. Your current settings stay as they are.

### Fixes

- **Shortcuts and websites:** a website now gets the keys it uses itself, as
  in Chrome. Ctrl+D duplicates in Figma again, and a key you moved to another
  shortcut in Settings is no longer taken by Sol. New tab, close tab, new
  window, reopen closed tab and switching tabs stay Sol's on every site.
- **Extension popups:** a popup that kept getting narrower, such as
  Bitwarden's, now opens at a readable width.
- **Sign in with Google:** Chrome's own sign-in prompt no longer appears. It
  could hold the mouse, so nothing on the screen could be clicked until it was
  closed.

## 0.5.0 — 2026-11-12

Your Arc comes with you: a full import from Arc, the Tab Switcher, Split View
for up to four tabs and screenshots.

- **Import from Arc:** Sol brings over your Arc Spaces with their Favorites,
  pinned tabs and folders, Today tabs, Split Views and archived tabs, together
  with each site's icon. Spaces keep their own Arc profiles. It works from the
  welcome screen and from Settings, where you can also choose an Arc backup
  folder or sidebar file.
- **Tab Switcher:** Ctrl+Tab goes back to the tab you used before. Hold Ctrl to
  see your five most recent tabs as cards with previews: Tab moves between
  them, Ctrl+W closes one, and letting go of Ctrl switches. The order is kept
  after a restart.
- **Split View for up to four tabs:** put two, three or four tabs side by side
  in any arrangement and drag the dividers to resize them. Drag a tab to the
  edge of a page to add it, move a pane by its header, or drag it onto the
  sidebar to take it out. Ctrl+Alt+arrows move between panes.
- **Screenshots:** press Ctrl+Shift+5 or the camera in the site controls, point
  at a part of the page or drag an area, adjust it, then copy or download it.
  You can also save the visible part or the whole page. Screenshots are saved
  to your download folder and show up in Downloads.
- **Super Copy:** Ctrl+Shift+C copies the page address without tracking
  parameters. Right-click the copy-link button for the same.
- **Check for Updates:** the menu checks right away and shows the download in
  its own window.

### Fixes

- **Add Extension:** the + in the site controls and Add Extension in the menu
  open the Chrome Web Store again instead of Outlook.
- **Command bar:** a suggestion picked with the arrow keys shows in the field,
  so you can edit it. An email address is searched instead of opened as a site
  and is not sent for search suggestions. Local network addresses such as
  192.168.1.1 open over HTTP, like localhost.
- **F1:** no longer opens Chrome's help page.

## 0.4.0 — 2026-11-11

A big clean-up: lots of fixes, a lighter and faster Sol, and a Chromium update.

- **One Archive:** the Archive now holds the closed tabs of all your Spaces,
  newest first. A tab closed in another Space shows that Space's name, and
  restoring it opens it in the Space you are in.
- **Back to the pinned page:** when a pinned tab has moved away from its saved
  address, hover its icon and click “Back to pinned url” to return.
- **Unread mail only:** mail cards show unread mail from the last week and
  refresh when you hover them or read mail in the tab.
- **Chromium update:** Sol's engine moves to Chromium 156.0.8078.88 with the
  security fixes Google released for Chrome 156 since the previous version.

### Fixes

- **Faster sidebar:** with many tabs open, switching, opening and closing tabs
  redraws only what changed, and Sol sends the sidebar far less data.
- **Lighter integrations:** the Gmail card reads Gmail's feed instead of loading
  Gmail in the background, and the X and WhatsApp badges no longer keep those
  sites open all the time. With pinned WhatsApp and X tabs, Sol used about
  500 MB less memory in our tests.
- **Narrow sidebar:** the sidebar can be as narrow as 150 px. Favorites
  rearrange into three or two columns and the bottom bar gets compact, so your
  Spaces stay in view.
- **Edit pinned tabs:** Edit… on a pinned tab opens right away in the middle of
  the browser, where you change its name and saved address.
- **Developer tools in their own window:** a separate DevTools window has Sol's
  controls at the top, so you can dock it again or close it right there, and
  the browser window no longer keeps a strip for it.
- **Volume in picture in picture:** the video window has its own volume
  slider, and YouTube's player follows it.
- **Wikipedia in your language:** the wiki Site Search opens the Wikipedia that
  matches the alphabet you type in.
- **Duplicate tabs:** Chrome's own session restore could add copies of a page
  to Today after a restart. Sol now turns it off.
- **Updates:** when a newer version comes out while an update is waiting, Sol
  downloads the newer one and installs it in one step.
- **Links that open a new tab:** links with a named target open in a tab
  instead of a small popup window.
- **Picture in picture:** the video window's Back to tab button returns to the
  tab the video came from.
- **Sidebar player:** the player no longer covers the last tab, and muted video
  previews on hover no longer bring it up.
- **Moving tabs to another profile:** the confirmation now appears in the middle
  of the window.
- **What's new:** Settings now links to the release notes on sol-browser.app
  instead of keeping its own copy.
- **Removed:** the Spotify mini-player and the YouTube picture-in-picture switch.
  Spotify does not play in Sol, and picture in picture works the same on every
  site.

## 0.3.0 — 2026-11-09

Integrations and Site Search.

- **Integrations:** hover a pinned Gmail, Outlook Mail, Google Calendar or Figma
  tab to see unread mail, today's agenda or your recent files, and start a new
  message or design right from the card. Turn each one on or off in Settings →
  Integrations.
- **Unread badges:** pinned WhatsApp and X tabs show a badge for unread messages
  and load when Sol starts, so the badge is there from the beginning.
- **New documents:** create a Google Doc, Word document or Figma design from the
  command bar. New Note opens in the app you choose in Settings.
- **Site Search:** type a shortcut like yt, wiki or gh in the command bar,
  press Tab and search that site directly. Add your own sites in Settings →
  Search.
- **Command bar actions:** press Tab in an empty command bar to find Sol's
  actions, such as History, Downloads, a new private window or pinning the tab,
  along with their keyboard shortcuts.
- **What's new after updates:** after Sol updates, it opens the changelog for the
  new version once.

### Fixes

- **Sign-in windows:** buttons like "Continue with Google" open a small window
  over Sol, instead of a full Chrome window with tabs on another monitor.
- **History titles:** web apps that rename their tab after loading, like Figma
  and Gmail, now keep their real titles in History.

## 0.2.0 — 2026-11-08

Browsing profiles are here.

- **Browsing profiles:** logins, cookies, history, extensions and passwords now
  stay separate. Assign a profile to one or more Spaces; existing browsing data
  stays in Default.
- **Profiles in Settings:** create and manage profiles in Settings. When you
  create one, choose the Spaces that should use it before confirming.
- **Space menu:** switch a Space's profile, edit its theme, add a folder, export
  or delete it from one place. The theme editor opens beside the full sidebar.
- **Passwords:** Sol saves and autofills passwords and offers to update one after
  you change it. Each profile has its own password manager, in Settings or the
  browser menu.
- **Updates in the floating sidebar:** Restart to update now shows there too.

### Fixes

- **Media controls:** they stay above the update notice instead of covering it.
- **Settings and managers:** Settings and the password and extension managers open
  on the browser's monitor and return focus to the browser when closed. They stay
  resizable, without minimize, maximize or fullscreen.
- **Save-password prompt:** it follows the browser when it moves, its manager link
  opens correctly, and closing a tab with a pending prompt is more reliable.

## 0.1.5 — 2026-11-07

Smoother tab switching.

- **Tab switching:** tabs that are not loaded yet switch immediately and show the
  Space's background until the page paints, so there are fewer white flashes.
- **Folders:** tabs cascade out of a folder when it opens and tuck back in quickly
  when it closes.
- **Website icons:** each tab now has its own icon. A GitHub Actions status change,
  for example, updates its own tab without changing the other GitHub tabs.

### Fixes

- **Collapsed folders:** unloading the active tab inside a collapsed folder no
  longer opens another tab from that folder.
- **Pinned tabs:** they restore the title of their saved address after unloading or
  restarting. Names you set yourself are kept.
- **DevTools:** docked DevTools respond to clicks and hover again after resizing the
  window or restoring it from the taskbar.
- **Tooltips:** removed the hover tooltips from the top bar and the device preview
  resize handles.

## 0.1.4 — 2026-11-06

Faster tabs, and Split View by dragging.

- **Tab switching:** tabs switch on mouse press. The previous page stays visible
  while the next one prepares its first frame, so there are fewer flashes.
- **Split View by dragging:** drag a tab toward the page to split it with the
  previously selected tab. Separate tabs now immediately restores the focused
  page to full size.
- **Back and Forward:** right-click either arrow to see the tab's history;
  middle-click to open the previous or next page in a new tab.
- **Zoom:** the address bar shows the current zoom and resets it on click. History
  and Downloads keep their own layout when page zoom changes.
- **Notifications:** copy and zoom toasts are more compact and replay on each action.

### Fixes

- **Language:** websites and extensions start with your Windows language
  preferences on a new profile. Existing website language choices are kept.
- **Taskbar:** updates keep Sol's taskbar identity, so pins are no longer duplicated.
- **External links:** on first launch from an external link, Sol opens the requested
  page directly.
- **Naming:** Settings and the import screen now show the Sol name.
- **Recovery:** recovery moves the interface profile aside before starting with a
  clean copy, keeping its files even when the History database is missing.

## 0.1.3 — 2026-11-06

A welcome for new profiles, a Space constructor, a better History and an
important security fix.

- **Security fix:** after the floating sidebar was used, the next start could open
  websites, logins and extensions in Sol's protected interface profile. Sites now
  always open in your browser profile. If yours were affected, Sol moves them back
  on the first start, so your logins, passwords and extensions stay.
- **Welcome:** new profiles start with a short intro, then bring your tabs, passwords
  and more from Chrome, Edge, Arc or Zen, make Sol your default browser and choose a
  search engine.
- **Space constructor:** a new Space is set up before it exists: name, icon and theme,
  then Create space. Switching Spaces fades the theme instead of jumping.
- **History by day:** History lists every day, and a click goes straight to any of
  them. Times follow your Windows clock, or pick 12- or 24-hour in Settings > General.
- **Short addresses:** History and Downloads open at sol://history and sol://downloads.
- **Updates while open:** Sol checks for updates every 4 hours while it runs, not only
  at start, so Restart to update appears without closing the browser.

### Fixes

- **Extensions:** if an extension ever lands in the interface profile, Sol cleans it
  up and restarts instead of closing on every start.

## 0.1.2 — 2026-11-05

Meet the Sol Web Installer.

- **Sol Web Installer:** Sol-Web-Installer.exe is a small download that fetches the
  latest Sol, checks it and installs it while the Sol logo fills up like water. The
  full offline setup is still available next to it.
- **First automatic update:** if you have Sol 0.1.1, this version arrives on its own:
  Restart to update appears at the bottom of the sidebar.

## 0.1.1 — 2026-11-04

Sol now updates itself.

- **Automatic updates:** Sol downloads new versions in the background. Restart to
  update at the bottom of the sidebar installs one; otherwise it applies the next
  time Sol starts.
- **New setup:** if Sol 0.1.0 is installed, Sol-Setup-0.1.1.exe replaces it and keeps
  your profile: tabs, Spaces, passwords and settings. Install it once by hand; later
  versions arrive on their own.

## 0.1.0 — 2026-11-04 (first release)

A browser for life after Arc.

- **Sidebar and Spaces:** a Windows browser with Spaces, Favorites, Pinned and Today
  in the sidebar. Today tabs archive themselves when you stop using them, and Clear
  above Today archives them all at once.
- **Split View, Link Peek and Picture-in-Picture:** PiP windows stack under Sol on the
  taskbar.
- **Command bar:** Ctrl+T or Ctrl+L searches the web, your open tabs and your history.
  An empty Space shows the address field, ready for typing.
- **Themes:** each Space has its own theme, with Acrylic and Mica window materials.
- **Import:** bring your browsing from Chrome, Edge, Arc and Zen, including saved passwords.
- **The everyday basics:** Chrome extensions, downloads and history pages, private
  windows and the Windows share sheet.
- **Printing:** Chrome's print preview, including Save as PDF (Ctrl+P).
