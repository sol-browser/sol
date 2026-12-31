# Sol Privacy Policy

Last updated: January 1, 2027. Covers [Sol](https://github.com/sol-browser/sol) for Windows, version 0.19.1 and later.

Sol doesn't have accounts or ads. It has no analytics of its own, it doesn't upload crash
reports, and there's no Sol server collecting your history, tabs or passwords.
Browser data stays on your PC unless you set up Sync.

That doesn't mean Sol never goes online by itself. It does, and some of those connections
go to Google, because Sol is built on Chromium. The ones I know of are
listed below. As always on the internet, any server you connect to sees your IP address and whatever technical details
come with the request.

## What's on your PC

Sol keeps browser data in `%LOCALAPPDATA%\Sol\User Data`, unless you started it with a
different profile folder. That's where you'll find your Spaces, tabs (open, pinned and archived),
settings, history, download list, cookies, sign-ins, cache, extensions and other site data.
Passwords go into Chromium's encrypted password store. There's also a log file, `cef.log`,
for troubleshooting. Sol doesn't send it anywhere.

When you import from another browser, Sol reads what you picked and saves its own copy. The
other browser's data isn't changed.

## Deleting it

**Uninstalling Sol does not remove your browser data.** If you want it gone, close Sol and
delete `%LOCALAPPDATA%\Sol\User Data`. There's no undo. Files you downloaded, and Sync files
in your cloud folder, are somewhere else and have to be deleted separately.

You can delete single visits from history or clear a whole period. Sol also drops visits
older than 90 days when it starts. One catch: Chromium keeps a history file of its own inside
the profile, and **clearing history in Sol doesn't clear that one**.

To remove cookies for the site you're on, open the site controls and choose Clear Cookies
from the "..." menu.

You can also delete a whole browsing profile in Settings > Profiles & data. Its cookies,
sign-ins, passwords, history, extensions and site data are removed the next time Sol starts.
This doesn't work for the Default profile.

## Private windows

A private window gets a temporary profile, which is thrown away when you close the window.
Its pages aren't added to your Sol history and it doesn't share cookies with your other
windows. Downloads do stay on your PC, and websites and your network can still see what
you're doing.

Starting with Sol 0.19.2, private windows don't send what you type to Google for
search suggestions. Older versions do, unless you've turned suggestions off.

## What Sol connects to by itself

| What for | Where | Can you turn it off? |
|---|---|---|
| Sol updates, checked at startup and then roughly every four hours | GitHub | No |
| Release notes, opened once after an update | `sol-browser.app` | No |
| Chromium's own services: component and extension updates, network time, Safe Browsing | Google | No |
| Ad blocker filter lists | Whoever hosts each list, including GitHub, GitLab, Cloudflare Pages, jsDelivr and AdGuard | Yes, in Settings > Ad blocker |
| A model for translating English pages, if your language needs one | Google Cloud Storage, where Mozilla hosts the models | No |

When I tested this, the traffic between Chromium and Google was encrypted except for a time
check and some component downloads. I haven't looked inside all of it, so I can't tell you
exactly what every request contains. Sol doesn't turn on Chromium's usage statistics or
crash reporting.

## What depends on the features you use

If Google is your search engine, what you type in the command bar is sent to Google to get
suggestions. This is on by default. Cookies aren't sent, and text with characters like `.`,
`:`, `/` or `@` is skipped. The switch is Settings > Search > Google search suggestions.

Pointing at a saved tab that isn't loaded can start loading it, so the site may see a visit
before you click. This is also on by default. To stop it, turn off "Load saved tabs when you
point at them" in Settings.

Translation happens on your PC, and the page text isn't sent to a translation service. Only
the models are downloaded, without cookies.

Integrations (Gmail, Google Calendar, Reddit and so on) are off in a new installation, but a
profile from an older version may still have them on. If one is on and you've pinned its site,
Sol uses your existing sign-in there to show things like unread counts, events or recent
files. Some of them check in the background every one to five minutes. Your PC talks to the
service directly. You can switch each one off in Settings > Integrations.

A GitHub Live Folder asks GitHub for your pull requests, again using your existing sign-in.
Page cards on an open Easel can reload their sites on a schedule. You can change the
schedule or set it to never.

Streaming DRM is off until you turn it on. Supported services then play in Microsoft's
WebView2, and those sign-ins are kept apart from the rest of Sol. If your PC doesn't have
WebView2, Sol can offer a separate component from GitHub instead. Either one may make its own
connections, and the streaming service has its own policy too.

## Sync

Sync is optional and still in beta. It writes encrypted files to a folder you choose, such as
one in OneDrive, Dropbox or Google Drive. Your Spaces, pinned tabs, Favorites and saved
passwords are in there. History, cookies and extensions aren't.

I never get these files. Your cloud provider stores them and can see their names, sizes and
when they change. The encryption key is protected by your passphrase, so if you forget it, I
can't recover it for you.

## Websites and extensions

Sites you visit get data from you directly, same as in any browser, and their own policies
apply. Extensions can see whatever the permissions you gave them allow. The ones from the
Chrome Web Store are downloaded from Google.

## sol-browser.app and GitHub

The website runs through Cloudflare and uses Cloudflare Web Analytics to count visits. That
includes the release notes page Sol opens after an update.

Downloads, updates and issues are on GitHub, which has its own privacy policy. Issues are
public, so anyone can read what you write there.

## Changes and questions

If something changes in how Sol handles data, I'll update this page. Older versions are in
the repository's history.

Got a question? [Open an issue](https://github.com/sol-browser/sol/issues), but please leave
out passwords, private addresses and other personal details.
