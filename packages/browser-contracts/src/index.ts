import { validSiteSearches, type SiteSearch, type SiteSearchActivation } from './site-search.ts';
import { isIntegrationId, validIntegrationSettings, type IntegrationId, type IntegrationSettings } from './integration-settings.ts';
export { integrationSettingsCatalog, integrationEnabled, unlistedIntegrations, type IntegrationId, type IntegrationSettings } from './integration-settings.ts';
export { defaultSiteSearches, defaultWikipediaUrl, validSiteSearch, validSiteSearches, type SiteSearch, type SiteSearchActivation } from './site-search.ts';
/** Services the Protected content helper plays (docs/codecs.md#protected-content-install). */
export const protectedMediaServices = ['spotify', 'netflix', 'disneyplus', 'hbomax', 'primevideo', 'appletv', 'applemusic',
  'paramountplus', 'crunchyroll', 'deezer', 'tidal'] as const;
export type ProtectedMediaService = typeof protectedMediaServices[number];
export const isProtectedMediaService = (value: unknown): value is ProtectedMediaService =>
  typeof value === 'string' && (protectedMediaServices as readonly string[]).includes(value);
export type TreeNode = { id: string; parentId: string; kind: 'folder' | 'tab'; title: string;
  url: string; position: number; pinned: boolean; expanded: boolean; live: boolean;
  favorite: boolean; archived: boolean; currentUrl: string; closing: boolean; crashed?: boolean; developerPage?: boolean;
  pageTitle?: string; customTitle?: boolean; favicon?: string; archivedAt?: number;
  mediaCamera?: boolean; mediaMicrophone?: boolean; muted?: boolean; audible?: boolean;
  /** A protected tab's service (integrations/protected_media_host.cpp kServices). */
  mediaService?: ProtectedMediaService; mediaPlaying?: boolean;
  xBadgeHidden?: boolean;
  /** "Keep loaded": never unloaded or archived on its own. */
  keepLoaded?: boolean;
  /** A folder's glyph id (folder-icon-model.ts); absent for a plain folder and for pages. */
  folderIcon?: string;
  /** A GitHub Live Folder's rows (docs/live-folders.md); only on such a folder. */
  liveFolder?: LiveFolder;
  /** Split View membership: the group's row (anchor), its 2-4 pages in on-screen reading order, its name. */
  splitAnchor?: string; splitPanes?: string[]; splitTitle?: string; splitHidden?: boolean;
  /** Space of a top-level Pinned/Today/archived entry; empty for Favorites and nested entries. */
  space?: string;
  /** The tab has a Link Peek (shown or parked with it): the preview's icon and title. */
  peek?: boolean; peekFavicon?: string; peekTitle?: string };
/** A Live Folder's rows from GitHub (workspace/live_folder_controller.cpp). A row whose pull
 *  request is open in a child tab names that tab; the tab is drawn in the row's place. */
export type LiveFolderRow = { key: string; url: string; group: 'review' | 'mine'; title: string; repo: string; number: number;
  draft?: boolean; isNew?: boolean; tabId?: string; author?: string; comments?: number;
  status?: string; checks?: 'success' | 'pending' | 'failure' };
export type LiveFolder = { source: 'github'; status: 'loading' | 'ready' | 'signedOut' | 'failed'; loading: boolean;
  updatedAt?: number; rows: LiveFolderRow[]; reviewCount: number };
const pullUrl = /^https:\/\/github\.com\/[A-Za-z0-9._-]{1,39}\/[A-Za-z0-9._-]{1,100}\/pull\/[1-9][0-9]{0,9}$/u;
export function validLiveFolder(value: unknown): value is LiveFolder {
  if (!object(value) || value.source !== 'github' || !['loading', 'ready', 'signedOut', 'failed'].includes(value.status as string) ||
      typeof value.loading !== 'boolean' || (value.updatedAt !== undefined && !integer(value.updatedAt)) ||
      !integer(value.reviewCount) || !Array.isArray(value.rows) || value.rows.length > 50) return false;
  const keys = new Set<string>();
  for (const row of value.rows as unknown[]) {
    if (!object(row) || typeof row.url !== 'string' || !pullUrl.test(row.url) || row.key !== row.url || keys.has(row.url) ||
        (row.group !== 'review' && row.group !== 'mine') || typeof row.title !== 'string' || !row.title || row.title.length > 300 ||
        typeof row.repo !== 'string' || !row.url.startsWith(`https://github.com/${row.repo}/pull/`) ||
        !integer(row.number) || !row.url.endsWith(`/pull/${row.number}`) ||
        (row.author !== undefined && (typeof row.author !== 'string' || row.author.length > 80)) ||
        (row.status !== undefined && (typeof row.status !== 'string' || row.status.length > 64)) ||
        (row.comments !== undefined && (!integer(row.comments) || row.comments > 1000000)) ||
        (row.checks !== undefined && !['success', 'pending', 'failure'].includes(row.checks as string)) ||
        (row.draft !== undefined && row.draft !== true) || (row.isNew !== undefined && row.isNew !== true) ||
        (row.tabId !== undefined && (typeof row.tabId !== 'string' || row.tabId.length !== 36))) return false;
    keys.add(row.url);
  }
  return (value.rows as Record<string, unknown>[]).filter(row => row.group === 'review').length === value.reviewCount;
}
/** A versioned favicon served by Sol to its trusted UI. */
export function isFaviconUrl(value: unknown): value is string {
  return typeof value === 'string' && value === value.trim() &&
    /^sol:\/\/ui\/favicon\/(?:(?!\.)[a-z0-9.-]{1,253}|loopback:https?:(?:localhost|127\.0\.0\.1|ipv6):\d{1,5}|origin:https?:(?!\.)[a-z0-9.-]{1,253}:\d{1,5}|google:(?:document|spreadsheets|forms|presentation|drawings))\/v[1-9][0-9]{0,19}$/u.test(value);
}
/** An Arc-style Space: its own Pinned, Today and theme (hue/intensity for its switcher dot). */
export type BrowsingProfileInfo = { id: string; name: string };
const validProfileId = (value: unknown): value is string => typeof value === 'string' &&
  (value === 'default' || /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(value));
function validProfiles(value: unknown): value is BrowsingProfileInfo[] {
  return Array.isArray(value) && value.length >= 1 && value.length <= 24 &&
    value.every(profile => object(profile) && validProfileId(profile.id) && typeof profile.name === 'string' &&
      !!profile.name.trim() && profile.name.length <= 40) &&
    new Set(value.map(profile => profile.id)).size === value.length;
}
export type SpaceInfo = { id: string; name: string; icon: string; position: number; hue: number; intensity: number; profileId?: string };
function validSpaceName(value: unknown): value is string {
  return typeof value === 'string' && value.length <= 40 && (value === '' || value.trim() !== '');
}
/** Complete ZWJ/skin-tone emoji, bounded in code points and UTF-8 bytes. */
export function validSpaceIcon(value:unknown):value is string {
  return typeof value==='string'&&Array.from(value).length<=16&&new TextEncoder().encode(value).length<=128&&!/[\u0000-\u0020\u007f\ud800-\udfff]/u.test(value);
}
/** A folder glyph id as native stores it (tree_store.h ValidFolderIcon); "" clears it. */
export function validFolderIcon(value: unknown): value is string {
  return typeof value === 'string' && (value === '' || (value.length <= 32 && /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/u.test(value)));
}
export type DockBounds = { x: number; y: number; width: number; height: number };
export type MediaInfo = { id: string; title: string; artist: string; playing: boolean; video: boolean; muted: boolean; time: number; duration: number;
  pipAvailable?: boolean;
  seekable?: boolean;
  previous?: boolean; next?: boolean;
  shuffle?: boolean; repeat?: 'off' | 'all' | 'one';
  /** The session's artwork as a PNG data URL. */ artwork?: string };
export type LibraryGlide = { id: number; from: number; to: number; duration: number; easing: [number, number, number, number] };
export type LinkPeekInfo = { id: string; url: string; title: string; bounds: DockBounds; area: DockBounds;
  loading: boolean; closing: boolean; crashed: boolean; canGoBack: boolean; canGoForward: boolean;
  composed?: boolean; opening?: boolean; returning?: boolean; canSplit?: boolean; depthReady?: boolean };
export type SplitPreset = 'columns' | 'rows' | 'main-left' | 'main-top' | 'grid';
export type SplitEdge = 'left' | 'right' | 'top' | 'bottom' | 'auto';
/** A divider between children |index| and |index|+1 of the container at |path|; |cross| is a linked 2x2 intersection. */
export type SplitDividerInfo = { path: number[]; index: number; axis: 'h' | 'v'; cross: boolean; share: number; bounds: DockBounds };
export type SplitViewInfo = { anchor: string; focused: string; expanded: string; resizing: boolean; linked: boolean; layout: string;
  canAdd: boolean; presets: SplitPreset[];
  /** A pane carried over the sidebar by its header: it leaves the split on release. */
  leaving?: string;
  panes: { id: string; bounds: DockBounds; canGoBack: boolean; canGoForward: boolean; loading: boolean; borderColor: string;
    devTools?: DevToolsInfo; devicePreview?: DevicePreview }[];
  dividers: SplitDividerInfo[] };
export type DevToolsInfo = { id: number; side: 'right' | 'bottom' | 'left' | 'window'; extent: number; header: DockBounds; divider: DockBounds };
export type DeviceSettings = { enabled: boolean; width: number; height: number; dpr: number; scale: number; mobile: boolean; touch: boolean };
export type DevicePreview = DeviceSettings & { id: number; pending: boolean; error: string; effectiveScale: number; toolbar: DockBounds; viewport: DockBounds; area: DockBounds };
export type LibrarySection = 'spaces' | 'archive' | 'downloads' | 'routes' | 'boosts' | 'easels';
export type CalendarMeeting = {
  id: string; revision: number; index: number; title: string;
  start: number; end: number; expires: number; tileOnly?: boolean;
};
export type Snapshot = { revision: number; canGoBack: boolean; canGoForward: boolean; probeMode: boolean;
  workspaceEnabled?: boolean; schemaVersion?: number; treeRevision?: number; ready?: boolean; error?: string; browserFullscreen?: boolean;
  windowKind?: 'workspace' | 'standalone';
  littleWindow?: { preferredSpace: string; destinations: { id: string; name: string; sameProfile: boolean }[] };
  /** The active page's zoom in percent when it is not 100 (the address bar's badge). */
  zoom?: number;
  /** A downloaded Sol version waiting for "Restart to update". */
  updateReady?: string;
  integrations?: IntegrationSettings;
  /** X's unread count from its counter, without a loaded X tab; absent when unknown. */
  xUnread?: number;
  /** WhatsApp's unread count from the last hidden check; absent when unknown. */
  whatsappUnread?: number;
  /** Reddit's unread bell notifications plus chats (integrations/reddit_unread.h), without a loaded Reddit tab; absent when unknown. */
  redditUnread?: number;
  mailUnread?: string[];
  meetings?: CalendarMeeting[];
  searchEngine?: SearchEngine; searchSuggestions?: boolean; siteSearches?: SiteSearch[]; siteSearchActivation?: SiteSearchActivation; shortcutLabels?: Record<string, string>;
  splitView?: SplitViewInfo;
  linkPeek?: LinkPeekInfo;
  /** Sidebar players (newest first, at most 3): tabs that played sound and are not on screen. */
  media?: MediaInfo[];
  protectedMedia?: boolean;
  sidebarVisible?: boolean; sidebarWidth?: number; sidebarResizing?: boolean; libraryOpen?: boolean; librarySection?: LibrarySection;
  /** The page edge's Library glide, while it waits for or plays it: page x (DIP) from and to,
   *  duration in ms and the CSS cubic-bezier. The page card plays the same glide and reports
   *  its start with library.glideStarted. */
  libraryGlide?: LibraryGlide;
  contentBounds?: { x: number; y: number; width: number; height: number };
  /** Floating sidebar origin at rest and full workspace dimensions, in DIP. */
  sidebarBackground?: { x: number; y: number; width: number; height: number };
  activeId?: string; url?: string; isLoading?: boolean; workspaceProbe?: boolean; nodes?: TreeNode[]; createdId?: string; newTabRequest?: number;
  organizationProbe?: boolean; organizationArmed?: boolean; organizationUnloadDecisions?: number; addressRequest?: number;
  /** A flow the docked sidebar should start (from the browser menu); id grows with each request. */
  sidebarRequest?: { id: number; action: 'newSpace' | 'newSpaceFromLibrary' | 'editSpace' | 'newFolder' };
  /** A private (incognito) window: nothing it browses is kept. */
  privateWindow?: boolean;
  /** Windows 11 system backdrop behind a translucent window (the UI paints a tint over it). */
  backdrop?: 'mica' | 'acrylic';
  /** Opacity of that tint in percent (Settings > Appearance), with |backdrop| only. */
  backdropTint?: number;
  sidebarAddressBar?: boolean;
  /** The active page has a developer toolbar above its content. */
  developerPage?: boolean;
  /** Extensions pinned to the top bar, in pin order. */
  pinnedExtensions?: { id: string; name: string; icon?: string }[];
  browsingProbe?: boolean; browsingPreserved?: boolean; popupCount?: number; windowClosing?: boolean; activeCrashed?: boolean;
  lifecycleMode?: 'full' | 'restore' | 'hold' | 'manual'; lifecycleArmedCount?: number; lifecycleInspections?: number; windowCloseCancelled?: number;
  notice?: string; noticeId?: number; shellExtensions?: number; windowMaximized?: boolean;
  translationOffer?: PageTranslation; translationPending?: true; translationOfferProbe?: boolean;
  downloads?: DownloadItem[]; downloadsStarted?: number; downloadsProbe?: boolean; theme?: Theme; paletteProbe?: boolean;
  spaces?: SpaceInfo[]; activeSpace?: string; profiles?: BrowsingProfileInfo[]; activeProfile?: string; devTools?: DevToolsInfo; devicePreview?: DevicePreview };
export type PageTranslation = { id: number; from: string; to: string; phase: 'offer' | 'working' | 'translated' | 'original' | 'error';
  toolbar: boolean; automatic?: true; download?: number };
export type SelectionTranslation = { from: string; to: string; phase: 'working' | 'translated' | 'same' | 'unavailable' | 'error'; text: string; download?: number };
export function validTranslationLanguage(value: unknown): value is string {
  return typeof value === 'string' && /^(?:[a-z]{2,3}|zh_hant)$/.test(value);
}
function translationLanguageList(value: unknown): value is string[] {
  return Array.isArray(value) && value.length <= 100 && value.every(validTranslationLanguage) && new Set(value).size === value.length;
}
function validTranslationProgress(value: unknown) {
  return value === undefined || (typeof value === 'number' && Number.isInteger(value) && value >= 0 && value <= 100);
}
export function parseSelectionTranslation(value: unknown): SelectionTranslation {
  if (!object(value) || !validTranslationLanguage(value.to) || (value.from !== '' && !validTranslationLanguage(value.from)) ||
      typeof value.phase !== 'string' || !['working', 'translated', 'same', 'unavailable', 'error'].includes(value.phase) ||
      typeof value.text !== 'string' || value.text.length > 22000 || (value.phase === 'translated') !== !!value.text ||
      !validTranslationProgress(value.download)) throw new Error('Invalid selection translation');
  return value as SelectionTranslation;
}
// Shell theme (Arc-style theme color): hue 0–359 replaces the authored purple,
// intensity is percent of the authored chroma (0 gray … 160), noise 0–100 is
// background grain. |dark| is the resolved mode (system follows Windows).
export type ThemeMode = 'light' | 'dark' | 'system';
export type ThemeCircle = { hue: number; distance: number; size: number };
export type ThemePalette = { version: 1 | 2; count: number; radius: number; lightness: number;
  harmony: number; kind: number; fill: number; circles?: ThemeCircle[]; rotation?: number };
export type Theme = { hue: number; intensity: number; mode: ThemeMode; noise: number; dark: boolean; palette?: ThemePalette };
export type SearchEngine = 'google' | 'duckduckgo' | 'bing' | 'brave';
export type Backdrop = 'none' | 'mica' | 'acrylic';
/** Tint over Mica/Acrylic in percent: 20-90 in steps of 5 (defaults: Acrylic 60, Mica 50). */
export const BACKDROP_TINT = { min: 20, max: 90, step: 5, acrylic: 60, mica: 50 } as const;
export function validBackdropTint(value: unknown): value is number {
  return typeof value === 'number' && Number.isInteger(value) && value >= BACKDROP_TINT.min && value <= BACKDROP_TINT.max && value % BACKDROP_TINT.step === 0;
}
/** Times on History and Downloads: the Windows short time format, or a fixed clock. */
export type Clock = 'system' | '12' | '24';
/** Windows screenshots in Library > Downloads: not asked yet, shown or hidden. */
export type LibraryScreenshots = 'ask' | 'show' | 'hide';
export type KeyBinding = { key: number; ctrl: boolean; shift: boolean; alt: boolean };
export type LinkRoute = { match: 'contains' | 'exact' | 'regex'; pattern: string; destination: string };
export type LinkRouting = { rules: LinkRoute[]; fallback: string };
export type LinkRoutingSnapshot = { routing: LinkRouting; revision: number };
export const maxLinkRoutes = 24;
export const maxLinkPatternBytes = 1024;
function validLinkDestination(value: unknown): value is string {
  return typeof value === 'string' && (value === 'littleSol' || value === 'recent' ||
    /^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$/u.test(value));
}
export function validLinkRouting(value: unknown): value is LinkRouting {
  if (!object(value) || Object.keys(value).length !== 2 || !validLinkDestination(value.fallback) ||
      !Array.isArray(value.rules) || value.rules.length > maxLinkRoutes) return false;
  return value.rules.every(rule => {
    if (!object(rule) || Object.keys(rule).length !== 3 || !validLinkDestination(rule.destination) ||
        typeof rule.pattern !== 'string' || !rule.pattern || rule.pattern.startsWith(' ') || rule.pattern.endsWith(' ') ||
        /[\x00-\x1f\x7f]/u.test(rule.pattern) || new TextEncoder().encode(rule.pattern).length > maxLinkPatternBytes) return false;
    // The native ICU engine validates regex syntax when saving the rules.
    if (rule.match === 'contains' || rule.match === 'regex') return true;
    if (rule.match !== 'exact' || !/^https?:\/\//u.test(rule.pattern)) return false;
    try {
      const url = new URL(rule.pattern);
      return !!url.hostname && !url.username && !url.password;
    } catch { return false; }
  });
}
export function parseLinkRoutingSnapshot(value: unknown): LinkRoutingSnapshot {
  if (!object(value) || !integer(value.revision) || value.revision < 0 || !validLinkRouting(value.routing))
    throw new Error('Invalid link routing snapshot');
  return { routing: value.routing, revision: value.revision };
}
export type BrowserPreferences = { schema: 1; searchEngine: SearchEngine; searchSuggestions?: boolean; siteSearches?: SiteSearch[]; siteSearchActivation?: SiteSearchActivation; autoArchiveHours?: number; autoPictureInPicture?: boolean; autoPipSites?: Record<string, boolean>; volumeSites?: Record<string, number>; pipButton?: boolean; preloadOnHover?: boolean; developerMode?: boolean; developerSites?: Record<string, boolean>; sidebarAddressBar?: boolean; spaceShortcutsAlt?: boolean; contentBlocker?: boolean; littleSolLinks?: boolean; littleSolClick?: boolean; littleSolHotkey?: boolean; unloadMinutes?: number; clock?: Clock; backdrop?: Backdrop; acrylicTint?: number; micaTint?: number; libraryScreenshots?: LibraryScreenshots; downloadDirectory: string; askDownload: boolean;
  littleSolBinding?: KeyBinding;
  linkRouting?: LinkRouting;
  notesProvider?: 'googleDocs' | 'word'; integrations?: IntegrationSettings; interfaceLanguage?: InterfaceLanguage;
  translationTarget?: string; translationOffers?: boolean; translationExcludedSites?: string[]; translationKnownLanguages?: string[];
  startup: 'restore' | 'newTab' | 'homepage'; homepage: string; shortcuts: Record<string, KeyBinding> };
export type InterfaceLanguage = 'system' | 'en' | 'uk';
export type KeyboardSetting = { action: string; title: string; label: string; defaultLabel: string; custom: boolean; editable: boolean };
export type SettingsCommand = { method: 'settings.get' | 'settings.ready' | 'settings.makeDefault' | 'settings.whatsNew'
    | 'settings.chooseDownloadFolder' | 'settings.resetDownloadFolder' | 'settings.resetShortcuts' }
  | { method: 'settings.set'; key: 'searchEngine' | 'startup' | 'homepage'; value: string }
  | { method: 'settings.set'; key: 'notesProvider'; value: 'googleDocs' | 'word' }
  | { method: 'settings.setIntegration'; provider: IntegrationId; enabled: boolean }
  | { method: 'settings.set'; key: 'siteSearches'; value: SiteSearch[] }
  | { method: 'settings.set'; key: 'siteSearchActivation'; value: SiteSearchActivation }
  | { method: 'settings.set'; key: 'backdrop'; value: Backdrop }
  | { method: 'settings.set'; key: 'acrylicTint' | 'micaTint'; value: number }
  | { method: 'settings.set'; key: 'clock'; value: Clock }
  | { method: 'settings.set'; key: 'interfaceLanguage'; value: InterfaceLanguage }
  | { method: 'settings.set'; key: 'askDownload' | 'searchSuggestions' | 'autoPictureInPicture' | 'pipButton' | 'preloadOnHover' | 'developerMode' | 'sidebarAddressBar' | 'spaceShortcutsAlt' | 'contentBlocker' | 'littleSolLinks' | 'littleSolClick' | 'littleSolHotkey'; value: boolean }
  | { method: 'settings.set'; key: 'autoArchiveHours' | 'unloadMinutes'; value: number }
  | { method: 'settings.shortcut'; action: string; binding: KeyBinding | null }
  | { method: 'settings.set'; key: 'translationTarget'; value: string }
  | { method: 'settings.set'; key: 'translationOffers'; value: boolean }
  | { method: 'settings.set'; key: 'translationKnownLanguages'; value: string[] }
  | { method: 'settings.allowTranslationSite'; origin: string }
  | { method: 'profile.create'; title: string; spaceIds?: string[] }
  | { method: 'profile.rename'; id: string; title: string }
  // Settings only: |id|'s Spaces and Favorites move to |profileId|; its data goes at the next start.
  | { method: 'profile.delete'; id: string; profileId: string }
  | ThemeCommand;
export type SettingsSnapshot = {
  translationLanguages?: string[];
  translationSourceLanguages?: string[];
  profiles?: BrowsingProfileInfo[]; activeProfile?: string;
  spaces?: SpaceInfo[];
  standalone?: boolean;
  theme: Theme; ready: boolean; spaceName: string; spaceId: string; version: string; chromiumVersion: string;
  defaultBrowser: { installed: boolean; registered: boolean; isDefault: boolean | null };
  preferences: BrowserPreferences; preferencesError: string; keyboard: KeyboardSetting[];
  /** Whether Windows' short time format uses AM/PM ("Same as Windows"). */
  systemHour12?: boolean;
  /** available: Windows 11 22H2+ and an engine with patch 12; active: this window is translucent. */
  backdrop?: { available: boolean; active: boolean };
};
/** Keyboard shortcuts Sol has (and custom bindings): native preferences.cpp has the same limit. 42 in 0.4.1. */
export const MAX_SHORTCUTS = 64;
export function parseSettingsSnapshot(raw: string): SettingsSnapshot {
  const value: unknown = JSON.parse(raw);
  if (object(value) && value.spaces !== undefined && (!Array.isArray(value.spaces) || value.spaces.length>24 ||
      new Set(value.spaces.map(space=>object(space)?space.id:undefined)).size!==value.spaces.length ||
      !value.spaces.every(space=>object(space) && typeof space.id==='string' && /^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$/u.test(space.id) &&
        validSpaceName(space.name) && validSpaceIcon(space.icon) &&
        validProfileId(space.profileId) && Array.isArray(value.profiles) && value.profiles.some(profile=>object(profile)&&profile.id===space.profileId))))
    throw new Error('Invalid profile Spaces');
  if (object(value) && value.profiles !== undefined && (!validProfiles(value.profiles) ||
      !value.profiles.some(profile => profile.id === value.activeProfile))) throw new Error('Invalid browsing profiles');
  if (!object(value) || !validTheme(value.theme) || typeof value.ready !== 'boolean' ||
      typeof value.spaceName !== 'string' || value.spaceName.length > 40 || typeof value.spaceId !== 'string' || value.spaceId.length > 36 ||
      typeof value.version !== 'string' || !/^\d+\.\d+\.\d+$/.test(value.version) ||
      typeof value.chromiumVersion !== 'string' || !/^\d+\.\d+\.\d+\.\d+$/.test(value.chromiumVersion) ||
      !object(value.defaultBrowser)) throw new Error('Invalid settings snapshot');
  const defaults = value.defaultBrowser;
  if (value.standalone !== undefined && typeof value.standalone !== 'boolean') throw new Error('Invalid settings window kind');
  if (typeof defaults.installed !== 'boolean' || typeof defaults.registered !== 'boolean' ||
      (defaults.isDefault !== null && typeof defaults.isDefault !== 'boolean')) throw new Error('Invalid default browser status');
  if (value.preferences === undefined) {
    value.preferences = { schema: 1, searchEngine: 'google', downloadDirectory: '', askDownload: false,
      startup: 'restore', homepage: 'https://www.google.com/', shortcuts: {} };
    value.preferencesError = 'Restart Sol to enable these settings.'; value.keyboard = [];
  }
  const prefs = value.preferences;
  if (object(prefs) && prefs.linkRouting !== undefined && !validLinkRouting(prefs.linkRouting)) throw new Error('Invalid link routing');
  if (object(prefs) && prefs.siteSearches !== undefined && !validSiteSearches(prefs.siteSearches)) throw new Error('Invalid site searches');
  if (object(prefs) && prefs.siteSearchActivation !== undefined && (typeof prefs.siteSearchActivation !== 'string' || !['spaceOrTab','tab'].includes(prefs.siteSearchActivation))) throw new Error('Invalid site search activation');
  if (object(prefs) && prefs.searchSuggestions !== undefined && typeof prefs.searchSuggestions !== 'boolean') throw new Error('Invalid suggestion preference');
  if (value.translationLanguages !== undefined && (!Array.isArray(value.translationLanguages) || value.translationLanguages.length > 100 ||
      !value.translationLanguages.every(validTranslationLanguage))) throw new Error('Invalid translation languages');
  if (value.translationSourceLanguages !== undefined && !translationLanguageList(value.translationSourceLanguages))
    throw new Error('Invalid translation source languages');
  if (object(prefs) && ((prefs.translationTarget !== undefined && prefs.translationTarget !== 'system' && !validTranslationLanguage(prefs.translationTarget)) ||
      (prefs.translationOffers !== undefined && typeof prefs.translationOffers !== 'boolean') ||
      (prefs.translationKnownLanguages !== undefined && !translationLanguageList(prefs.translationKnownLanguages)) ||
      (prefs.translationExcludedSites !== undefined && (!Array.isArray(prefs.translationExcludedSites) || prefs.translationExcludedSites.length > 500 ||
        !prefs.translationExcludedSites.every(site => typeof site === 'string' && site.length <= 300))))) throw new Error('Invalid translation preferences');
  if (object(prefs) && prefs.notesProvider !== undefined && (typeof prefs.notesProvider !== 'string' || !['googleDocs', 'word'].includes(prefs.notesProvider))) throw new Error('Invalid Notes provider');
  if (object(prefs) && prefs.integrations !== undefined && !validIntegrationSettings(prefs.integrations)) throw new Error('Invalid integrations');
  if (object(prefs) && prefs.unloadMinutes !== undefined && (typeof prefs.unloadMinutes !== 'number' || ![0,15,30,60,120,360].includes(prefs.unloadMinutes))) throw new Error('Invalid unload preference');
  if (object(prefs) && prefs.clock !== undefined && !['system', '12', '24'].includes(String(prefs.clock))) throw new Error('Invalid clock preference');
  if (object(prefs) && prefs.libraryScreenshots !== undefined && !['ask', 'show', 'hide'].includes(String(prefs.libraryScreenshots))) throw new Error('Invalid screenshots preference');
  if (value.systemHour12 !== undefined && typeof value.systemHour12 !== 'boolean') throw new Error('Invalid system clock');
  if (object(prefs) && prefs.backdrop !== undefined && !['none', 'mica', 'acrylic'].includes(String(prefs.backdrop))) throw new Error('Invalid backdrop preference');
  for (const key of ['acrylicTint', 'micaTint'] as const)
    if (object(prefs) && prefs[key] !== undefined && !validBackdropTint(prefs[key])) throw new Error('Invalid backdrop tint');
  if (value.backdrop !== undefined && (!object(value.backdrop) || typeof value.backdrop.available !== 'boolean' ||
      typeof value.backdrop.active !== 'boolean')) throw new Error('Invalid backdrop status');
  if (object(prefs) && prefs.pipButton !== undefined && typeof prefs.pipButton !== 'boolean') throw new Error('Invalid picture-in-picture button preference');
  if (object(prefs) && prefs.sidebarAddressBar !== undefined && typeof prefs.sidebarAddressBar !== 'boolean') throw new Error('Invalid address bar preference');
  if (object(prefs) && prefs.spaceShortcutsAlt !== undefined && typeof prefs.spaceShortcutsAlt !== 'boolean') throw new Error('Invalid Space shortcut preference');
  if (object(prefs) && prefs.preloadOnHover !== undefined && typeof prefs.preloadOnHover !== 'boolean') throw new Error('Invalid hover preload preference');
  if (object(prefs) && prefs.developerMode !== undefined && typeof prefs.developerMode !== 'boolean') throw new Error('Invalid developer mode preference');
  if (object(prefs) && prefs.contentBlocker !== undefined && typeof prefs.contentBlocker !== 'boolean') throw new Error('Invalid content blocker preference');
  for (const key of ['littleSolLinks', 'littleSolClick', 'littleSolHotkey'] as const)
    if (object(prefs) && prefs[key] !== undefined && typeof prefs[key] !== 'boolean') throw new Error('Invalid Little Sol preference');
  if (object(prefs) && prefs.interfaceLanguage !== undefined && prefs.interfaceLanguage !== 'system' &&
      prefs.interfaceLanguage !== 'en' && prefs.interfaceLanguage !== 'uk') throw new Error('Invalid interface language');
  if (object(prefs) && prefs.autoPictureInPicture !== undefined && typeof prefs.autoPictureInPicture !== 'boolean') throw new Error('Invalid picture-in-picture preference');
  if (object(prefs) && prefs.autoArchiveHours !== undefined && (typeof prefs.autoArchiveHours!=='number' || ![0,12,24,48,168].includes(prefs.autoArchiveHours))) throw new Error('Invalid archive preference');
  if (!object(prefs) || prefs.schema !== 1 || !['google', 'duckduckgo', 'bing', 'brave'].includes(String(prefs.searchEngine)) ||
      typeof prefs.downloadDirectory !== 'string' || prefs.downloadDirectory.length > 32767 || typeof prefs.askDownload !== 'boolean' ||
      !['restore', 'newTab', 'homepage'].includes(String(prefs.startup)) || typeof prefs.homepage !== 'string' || prefs.homepage.length > 4096 ||
      !object(prefs.shortcuts) || Object.keys(prefs.shortcuts).length > MAX_SHORTCUTS || typeof value.preferencesError !== 'string' ||
      !Array.isArray(value.keyboard) || value.keyboard.length > MAX_SHORTCUTS) throw new Error('Invalid browser preferences');
  for (const binding of Object.values(prefs.shortcuts)) if (!validKeyBinding(binding)) throw new Error('Invalid saved shortcut');
  if (prefs.littleSolBinding !== undefined && !validLittleSolBinding(prefs.littleSolBinding)) throw new Error('Invalid Little Sol shortcut');
  for (const row of value.keyboard) if (!object(row) || typeof row.action !== 'string' || row.action.length > 32 ||
      typeof row.title !== 'string' || row.title.length > 80 || typeof row.label !== 'string' || row.label.length > 80 ||
      typeof row.defaultLabel !== 'string' || row.defaultLabel.length > 80 || typeof row.custom !== 'boolean' || typeof row.editable !== 'boolean')
    throw new Error('Invalid keyboard settings');
  return value as SettingsSnapshot;
}
function validKeyBinding(value: unknown): value is KeyBinding {
  return object(value) && Number.isSafeInteger(value.key) && (value.key as number) > 0 && (value.key as number) <= 255 &&
    typeof value.ctrl === 'boolean' && typeof value.shift === 'boolean' && typeof value.alt === 'boolean';
}
function validLittleSolBinding(value: unknown): value is KeyBinding {
  if (!validKeyBinding(value) || Number(value.ctrl) + Number(value.alt) + Number(value.shift) < 2) return false;
  const { key } = value;
  return (key >= 48 && key <= 57) || (key >= 65 && key <= 90) || (key >= 112 && key <= 135 && key !== 123);
}
export const DEFAULT_THEME: Theme = { hue: 307, intensity: 100, mode: 'light', noise: 0, dark: false };
export type ThemeCommand = { method: 'workspace.setTheme'; hue: number; intensity: number; mode: ThemeMode;
  noise: number; save: boolean; palette?: ThemePalette; spaceId?: string };
export function validPalette(value: unknown): value is ThemePalette {
  if (!object(value)) return false;
  const rotated=Object.hasOwn(value,'rotation');
  if(Object.keys(value).length !== (value.version===2?8+Number(rotated):7))return false;
  const range = (v: unknown, lo: number, hi: number) => Number.isSafeInteger(v) && (v as number) >= lo && (v as number) <= hi;
  return (!rotated||value.version===2&&range(value.rotation,0,359)) && (value.version === 1 || value.version === 2 && Array.isArray(value.circles) && value.circles.length===3 && value.circles.every(c=>object(c)&&Object.keys(c).length===3&&range(c.hue,0,359)&&range(c.distance,0,1000)&&range(c.size,18,62))) && range(value.count,1,3) && range(value.radius,20,950) && range(value.lightness,12,88) &&
    range(value.harmony,0,2) && range(value.kind,0,2) && range(value.fill,0,100);
}
export function validTheme(t: unknown): t is Theme {
  if (typeof t !== 'object' || t === null) return false;
  const v = t as Record<string, unknown>;
  const int = (x: unknown, max: number) => Number.isSafeInteger(x) && (x as number) >= 0 && (x as number) <= max;
  return int(v.hue, 359) && int(v.intensity, 160) && int(v.noise, 100) && typeof v.dark === 'boolean'
    && (v.mode === 'light' || v.mode === 'dark' || v.mode === 'system') && (v.palette === undefined || validPalette(v.palette));
}
// Native exposes no file paths; byte counts are doubles (> 2^31), total -1 when unknown.
export type DownloadState = 'in_progress' | 'paused' | 'complete' | 'canceled' | 'interrupted';
export type DownloadItem = { id: number; name: string; origin: string; state: DownloadState; received: number; total: number; speed: number };
export type DownloadAction = 'cancel' | 'pause' | 'resume' | 'open' | 'show' | 'remove' | 'drag';
export type ShortcutAction = 'address' | 'newTab' | 'closeTab' | 'nextTab' | 'previousTab' | 'sidebar' | 'pin' | 'back' | 'forward' | 'reload' | 'reloadBypass' | 'stop' | 'focusPage' | 'closeWindow' | 'devTools' | 'history' | 'downloads' | 'historyPage' | 'reopenClosed'
  | 'space1' | 'space2' | 'space3' | 'space4' | 'space5' | 'space6' | 'space7' | 'space8' | 'space9' | 'fullscreen' | 'settings' | 'newWindow' | 'pictureInPicture' | 'newPrivateWindow' | 'print' | 'copyUrl' | 'recentTab' | 'recentTabBack' | 'screenshot' | 'fullPageScreenshot' | 'capture'
  | 'splitFocusLeft' | 'splitFocusRight' | 'splitFocusUp' | 'splitFocusDown' | 'splitExpand' | 'copyMarkdown' | 'copyRichLink';
export type SpacePlacement = { targetId: string; mode: 'before' | 'after' | 'inside'; section: 'pinned' | 'today' };
export type TreeMutation =
  | { method: 'split.create'; id: string; otherId: string; vertical: boolean }
  | { method: 'split.remove'; id: string }
  | { method: 'split.swap'; id: string; a?: string; b?: string }
  | { method: 'split.removePane'; id: string; page: string }
  | { method: 'split.rename'; id: string; title: string }
  | { method: 'tree.createFolder'; parentId: string; title: string }
  | { method: 'tree.createTab'; parentId: string; title: string; url: string }
  | { method: 'tree.rename'; id: string; title: string }
  | { method: 'tree.setFolderIcon'; id: string; icon: string }
  | { method: 'tree.move'; id: string; parentId: string; position: number }
  | { method: 'tree.place'; id: string; parentId: string; position: number; section: 'pinned' | 'today' | 'favorites' }
  | { method: 'tree.pin' | 'tree.expand'; id: string; value: boolean }
  | { method: 'tree.activate' | 'tree.close' | 'tree.archive' | 'tree.restore' | 'tree.reset' | 'tree.usePageTitle'; id: string }
  | { method: 'tree.removeFolder'; id: string; confirmation?: { revision: number; tabs: number } }
  | { method: 'tree.moveToSpace'; id: string; space: string; unload?: boolean; placement?: SpacePlacement }
  | { method: 'space.create'; title: string; icon: string; profileId?: string }
  | { method: 'profile.create'; title: string; spaceIds?: string[] }
  | { method: 'profile.rename'; id: string; title: string }
  | { method: 'space.profile'; id: string; profileId: string }
  | { method: 'space.export'; id: string; space: string }
  | { method: 'space.edit'; id: string; title: string; icon: string }
  | { method: 'space.delete' | 'space.switch'; id: string }
  | { method: 'space.move'; id: string; position: number };
// Passive shell-only queries. arm returns a positive token, show/hide return 0, never a snapshot.
export type ToolbarHintRequest =
  | { method: 'toolbar.hint'; action: 'arm' }
  | { method: 'toolbar.hint'; action: 'show'; token: number; kind: 'button' | 'information'; text: string;
      x: number; y: number; width: number; height: number }
  | { method: 'toolbar.hint'; action: 'hide'; token: number };

export type Command = { method: 'browser.getSnapshot' | 'navigation.back' | 'navigation.forward' | 'navigation.reload' | 'navigation.stop' | 'navigation.copyLink' | 'navigation.resetZoom' | 'workspace.openDroppedFiles' | 'settings.openProfiles' }
  | { method: 'translation.accept'; id: number }
  | { method: 'probe.translationPanel'; action: 'options' | 'choose' | 'english' | 'original' | 'undo' | 'never' | 'excluded' |
      'settings' | 'shown' | 'hidden' | 'known' | 'selectText' | 'selectionMenu' | 'selectionPick' | 'activate' | 'start' }
  | { method: 'navigation.openEntry'; offset: -1 | 1 }
  | { method: 'navigation.historyMenu'; x: number; y: number; width: number; height: number }
  | { method: 'media.control'; id: string; action: 'toggle' | 'mute' | 'dismiss' | 'open' | 'pip' | 'previous' | 'next' | 'shuffle' | 'repeat' }
  | { method: 'media.control'; id: string; action: 'seek'; value: number }
  | { method: 'live.create'; title: string }
  | { method: 'live.refresh' | 'live.convert'; id: string }
  | { method: 'live.open'; id: string; key: string }
  | { method: 'linkPeek.control'; id: string; action: 'close' | 'promote' | 'split' | 'back' | 'forward' | 'reload' | 'stop' | 'hoverClose' | 'hoverSplit' | 'hoverPromote' | 'hoverNone' }
  | { method: 'split.focus' | 'split.expand' | 'split.beginMove'; id: string }
  | { method: 'split.beginResize'; id: string; path: number[]; index: number; cross: boolean }
  | { method: 'split.nudge'; id: string; path: number[]; index: number; delta: -1 | 0 | 1 }
  /** |page| joins beside the pane |target| ('' for the whole area). */
  | { method: 'split.add'; id: string; target: string; edge: SplitEdge; page: string }
  | { method: 'split.preset'; id: string; preset: SplitPreset }
  | { method: 'split.navigate'; id: string; action: 'back' | 'forward' | 'reload' | 'stop' | 'address' | 'copy' }
  | { method: 'split.site' | 'split.menu'; id: string; x: number; y: number; width: number; height: number }
  | { method: 'browser.shortcut'; action: ShortcutAction }
  | { method: 'browser.restartToUpdate' }
  | { method: 'workspace.setSidebarVisible'; visible: boolean }
  | { method: 'library.setOpen'; open: boolean }
  | { method: 'library.setSection'; section: LibrarySection }
  /** The page card started Library glide |id| |elapsed| ms ago; the native page edge follows its clock. */
  | { method: 'library.glideStarted'; id: number; elapsed: number }
  /** The sidebar's Create Space form; its theme is previewed by the spaceTheme editor. */
  | { method: 'easel.new' } | { method: 'space.startCreate' } | { method: 'space.cancelDraft'; themed: boolean; library: boolean }
  | { method: 'space.createDraft'; title: string; icon: string; themed: boolean; library: boolean; profileId?: string }
  /** Library: the window's modal confirms before a Space is deleted. */
  | { method: 'space.confirmDelete'; id: string }
  /** The folder glyph picker popover, hanging from the folder's icon (sidebar DIP). */
  | { method: 'folder.chooseIcon'; id: string; x: number; y: number; width: number; height: number }
  /** Deleting a folder with contents: the window's modal asks first. */
  | { method: 'folder.confirmDelete'; id: string }
  | { method: 'workspace.setSidebarWidth'; width: number; save: boolean }
  | { method: 'workspace.beginSidebarResize' }
  | { method: 'devtools.control'; id: number; action: 'right' | 'bottom' | 'left' | 'window' | 'close' | 'device' | 'focus' }
  | { method: 'devtools.resize' | 'devtools.resizeLive'; id: number; extent: number }
  | ({ method: 'devtools.emulate'; id: number } & DeviceSettings)
  | ThemeCommand
  | { method: 'window.control'; action: 'minimize' | 'toggleMaximize' | 'close' }
  // Sidebar address layout: the command bar opens over the header's address field (DIP in the sending document).
  | { method: 'address.open' | 'workspace.addressAnchor'; x: number; y: number; width: number; height: number }
  | { method: 'window.sendToSpace'; space: string }
  | { method: 'downloads.control'; id: number; action: DownloadAction }
  | { method: 'downloads.clear' }
  | { method: 'menu.main'; x: number; y: number; width: number; height: number }
  | { method: 'menu.copy' | 'menu.littleSpaces'; x: number; y: number; width: number; height: number }
  | { method: 'extension.open' | 'extension.menu'; id: string; x: number; y: number; width: number; height: number }
  | { method: 'tab.duplicate' | 'tab.detach' | 'tab.dragEnded' | 'tab.copyLink' | 'tab.setHome' | 'tab.archiveOthers' | 'tab.archiveBelow' | 'tab.clearToday' | 'tab.moveToNewSpace'; id: string }
  | { method: 'tab.dragStarted'; id: string; previousId: string | null }
  | { method: 'tab.dragCancel'; id: string }
  | { method: 'tab.preload'; id: string }
  | { method: 'tab.editPinned'; id: string }
  | { method: 'tab.confirmMoveToSpace'; id: string; space: string }
  | { method: 'tab.mute'; id: string; muted: boolean }
  | { method: 'tab.setXBadgeHidden'; id: string; hidden: boolean }
  | { method: 'tab.setKeepLoaded'; id: string; keep: boolean }
  | { method: 'tab.setIntegration'; id: string; provider: IntegrationId; enabled: boolean }
  | { method: 'panel.open'; kind: 'archive' | 'downloads' | 'site' | 'history' | 'space' | 'newSpace' | 'spaceTheme' | 'translation';
      x: number; y: number; width: number; height: number; offerId?: number }
  | { method: 'integration.joinMeeting' | 'integration.dismissMeeting'; id: string; revision: number; index: number }
  | { method: 'integration.preview'; id: string; pull?: string; x: number; y: number; width: number; height: number }
  | { method: 'navigation.load'; url: string }
  | { method: 'developer.action'; id: string; action: 'copy' | 'portrait' | 'capture' | 'console' | 'network' | 'inspect' | 'site' }
  | { method: 'developer.action'; id: string; action: 'navigate'; url: string }
  | { method: 'probe.commandInput'; url: string }
  | { method: 'probe.commandCancel' }
  /** Probes only: native clicks the open popover's button with this label, or matching this selector. */
  | { method: 'probe.panelClick'; text: string } | { method: 'probe.panelClick'; selector: string }
  | { method: 'probe.contextMenuSelect'; action?: 'rename' | 'removeFolder' | 'editTheme' }
  | (TreeMutation & { expectedRevision: number });

const object = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null;
export const sidebarMenuActions = ['cancel', 'activate', 'expand', 'rename', 'folderIcon', 'automaticTitle', 'newFolder', 'newTab', 'showArchive', 'restore', 'reset', 'favorites', 'pinned', 'today', 'folder', 'up', 'down', 'close', 'archive', 'removeFolder', 'duplicate', 'detach', 'mute', 'unmute', 'space', 'newSpace', 'split', 'unsplit', 'swapSplit', 'renamePane',
  'copyLink', 'setHome', 'editPinned', 'archiveOthers', 'archiveBelow', 'newSpaceWith', 'editTheme', 'setProfile', 'newProfile', 'exportSpace', 'deleteSpace', 'keepLoaded', 'allowUnload', 'showXBadge', 'hideXBadge', 'enableIntegration', 'disableIntegration',
  'newLiveFolder', 'refreshLive', 'convertLive', 'newEasel'] as const;
export type SidebarMenuChoice = { action: typeof sidebarMenuActions[number]; targetId: string };
export function parseSidebarMenuChoice(raw: string): SidebarMenuChoice {
  const choice: unknown = JSON.parse(raw);
  if (!object(choice) || Object.keys(choice).length !== 2 || !sidebarMenuActions.includes(choice.action as SidebarMenuChoice['action']) ||
      typeof choice.targetId !== 'string' || (choice.action === 'enableIntegration' || choice.action === 'disableIntegration' ? !isIntegrationId(choice.targetId) :
        choice.action === 'setProfile' ? !validProfileId(choice.targetId) : choice.action === 'exportSpace' ? !/^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$/u.test(choice.targetId) : (choice.action === 'folder' || choice.action === 'space' || choice.action === 'split' || choice.action === 'renamePane' ? !/^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$/iu.test(choice.targetId) : choice.targetId !== '')))
    throw new Error('Invalid sidebar menu choice');
  return choice as SidebarMenuChoice;
}
const integer = (v: unknown): v is number => typeof v === 'number' && Number.isSafeInteger(v) && v >= 0;
const dockBounds = (r: unknown) => object(r) && ['x', 'y', 'width', 'height'].every(k => typeof r[k] === 'number' && Number.isFinite(r[k]) && (r[k] as number) >= 0 && (r[k] as number) <= 65536);
const validSidebarBackground = (r: unknown) => object(r) && dockBounds(r) &&
  ['x', 'y', 'width', 'height'].every(k => integer(r[k])) &&
  (r.x as number) < (r.width as number) && (r.y as number) < (r.height as number);
const validDevTools = (d: unknown) => object(d) && integer(d.id) && ['right', 'bottom', 'left', 'window'].includes(d.side as string) && integer(d.extent)
  && dockBounds(d.header) && dockBounds(d.divider);
function validDevicePreview(d: unknown) {
  const range = (n: unknown, min: number, max: number) => typeof n === 'number' && Number.isFinite(n) && n >= min && n <= max;
  return object(d) && integer(d.id) && integer(d.width) && range(d.width, 50, 9999) && integer(d.height) && range(d.height, 50, 9999)
    && range(d.dpr, 1, 4) && range(d.scale, 0, 2) && range(d.effectiveScale, .001, 2)
    && !['enabled', 'mobile', 'touch', 'pending'].some(k => typeof d[k] !== 'boolean') && typeof d.error === 'string' && d.error.length <= 240
    && dockBounds(d.toolbar) && dockBounds(d.viewport) && dockBounds(d.area);
}
/** Theme traffic retains the existing tree objects and cannot change page state.
 *  Live sidebar/DevTools divider drags replace only the sidebar width and the
 *  dock/device layout. */
export function parseSnapshotUpdate(raw:string, previous?:Snapshot):Snapshot {
  const delta:unknown=JSON.parse(raw);
  if(object(delta)&&delta.layoutOnly===true){
    if(!integer(delta.revision)||Object.keys(delta).some(k=>!['layoutOnly','revision','sidebarWidth','sidebarResizing','contentBounds','sidebarBackground','devTools','devicePreview','splitView'].includes(k))
      ||(delta.sidebarWidth!==undefined&&(!integer(delta.sidebarWidth)||delta.sidebarWidth<150||delta.sidebarWidth>480))
      ||typeof delta.sidebarResizing!=='boolean'||(delta.contentBounds!==undefined&&!dockBounds(delta.contentBounds))
      ||(delta.sidebarBackground!==undefined&&!validSidebarBackground(delta.sidebarBackground))
      ||(delta.devTools!==undefined&&!validDevTools(delta.devTools))||(delta.devicePreview!==undefined&&!validDevicePreview(delta.devicePreview))
      ||(delta.splitView!==undefined&&!validSplitView(delta.splitView)))
      throw new Error('Invalid layout update');
    if(!previous)throw new Error('Layout update requires an initial snapshot');
    if(delta.revision<previous.revision)return previous;
    return {...previous,revision:delta.revision,sidebarWidth:(delta.sidebarWidth as number|undefined)??previous.sidebarWidth,sidebarResizing:delta.sidebarResizing,
      contentBounds:(delta.contentBounds as Snapshot['contentBounds'])??previous.contentBounds,
      sidebarBackground:(delta.sidebarBackground as Snapshot['sidebarBackground'])??previous.sidebarBackground,
      devTools:delta.devTools as Snapshot['devTools'],devicePreview:delta.devicePreview as Snapshot['devicePreview'],
      splitView:delta.splitView as Snapshot['splitView']};
  }
  if(!object(delta)||delta.themeOnly!==true)return parseSnapshot(raw);
  if(Object.keys(delta).length!==4||!integer(delta.revision)||typeof delta.activeSpace!=='string'||!validTheme(delta.theme))
    throw new Error('Invalid theme update');
  if(!previous)throw new Error('Theme update requires an initial snapshot');
  if(delta.revision<=previous.revision)return previous;
  if(delta.activeSpace!==previous.activeSpace)throw new Error('Theme update targets a different space');
  return {...previous,revision:delta.revision,theme:delta.theme};
}
/** The archive of every Space: archived tabs are not in the snapshot. Rows use
 *  the snapshot's node format; the Archive panel and probes ask for them. */
export function parseArchive(value: unknown): TreeNode[] {
  if (!Array.isArray(value) || value.length > 100000) throw new Error('Invalid archive');
  const ids = new Set<string>();
  for (const n of value as unknown[]) {
    if (!object(n) || typeof n.id !== 'string' || n.id.length !== 36 || ids.has(n.id) || n.kind !== 'tab' || n.archived !== true
      || n.pinned !== false || n.favorite !== false || n.live !== false || n.closing !== false || n.parentId !== ''
      || typeof n.title !== 'string' || n.title.length > 240 || typeof n.url !== 'string' || n.url.length > 4096
      || typeof n.currentUrl !== 'string' || !integer(n.position) || typeof n.expanded !== 'boolean'
      || !(typeof n.archivedAt === 'number' && Number.isSafeInteger(n.archivedAt) && n.archivedAt >= 0)
      || (n.pageTitle !== undefined && (typeof n.pageTitle !== 'string' || n.pageTitle.length > 240))
      || (n.customTitle !== undefined && typeof n.customTitle !== 'boolean')
      || (n.space !== undefined && (typeof n.space !== 'string' || (n.space !== '' && n.space.length !== 36)))
      || (n.favicon !== undefined && !isFaviconUrl(n.favicon))
      || !validSplitMembership(n)) throw new Error('Invalid archived tab');
    ids.add(n.id);
  }
  return value as TreeNode[];
}
export function parseSnapshot(raw: string): Snapshot {
  const s: unknown = JSON.parse(raw);
  if (!object(s) || !integer(s.revision) || typeof s.canGoBack !== 'boolean' || typeof s.canGoForward !== 'boolean'
    || typeof s.probeMode !== 'boolean') throw new Error('Invalid native snapshot');
  if (s.workspaceEnabled === true) {
    if (s.integrations !== undefined && !validIntegrationSettings(s.integrations)) throw new Error('Invalid integrations');
    if (s.mailUnread !== undefined && (!Array.isArray(s.mailUnread) || s.mailUnread.length > 96 ||
        s.mailUnread.some(id => typeof id !== 'string' || id.length !== 36))) throw new Error('Invalid unread mail tabs');
    if (s.meetings !== undefined && (!Array.isArray(s.meetings) || s.meetings.length > 96 ||
        s.meetings.some(m => !object(m) || typeof m.id !== 'string' || m.id.length !== 36 ||
          !integer(m.revision) || !integer(m.index) || m.index >= 8 || typeof m.title !== 'string' ||
          m.title.length > 400 || !integer(m.start) || !integer(m.end) || m.end <= m.start ||
          (m.tileOnly !== undefined && typeof m.tileOnly !== 'boolean') || !integer(m.expires)))) throw new Error('Invalid calendar reminders');
    for (const field of ['xUnread', 'whatsappUnread', 'redditUnread'])
      if (s[field] !== undefined && (!integer(s[field]) || (s[field] as number) < 0 || (s[field] as number) > 999999)) throw new Error('Invalid unread count');
    if (s.searchEngine !== undefined && !['google','duckduckgo','bing','brave'].includes(String(s.searchEngine))) throw new Error('Invalid search engine');
    if (s.searchSuggestions !== undefined && typeof s.searchSuggestions !== 'boolean') throw new Error('Invalid suggestion preference');
    if (s.siteSearches !== undefined && !validSiteSearches(s.siteSearches)) throw new Error('Invalid site searches');
    if (s.siteSearchActivation !== undefined && (typeof s.siteSearchActivation !== 'string' || !['spaceOrTab','tab'].includes(s.siteSearchActivation))) throw new Error('Invalid site search activation');
    if (s.updateReady !== undefined && (typeof s.updateReady !== 'string' || s.updateReady.length > 40 || !/^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$/u.test(s.updateReady))) throw new Error('Invalid update version');
    if (s.browserFullscreen !== undefined && typeof s.browserFullscreen!=='boolean') throw new Error('Invalid fullscreen state');
    if (s.protectedMedia !== undefined && typeof s.protectedMedia !== 'boolean') throw new Error('Invalid Protected Media state');
    if (s.zoom !== undefined && (!integer(s.zoom) || (s.zoom as number) < 1 || (s.zoom as number) > 1000)) throw new Error('Invalid zoom');
    if (s.libraryGlide !== undefined) {
      const g = s.libraryGlide;
      if (!object(g) || !integer(g.id) || !integer(g.from) || !integer(g.to) || !integer(g.duration) || (g.duration as number) > 2000 ||
          !Array.isArray(g.easing) || g.easing.length !== 4 || !g.easing.every(v => typeof v === 'number' && Number.isFinite(v)) ||
          [0, 2].some(i => (g.easing as number[])[i] < 0 || (g.easing as number[])[i] > 1)) throw new Error('Invalid Library glide');
    }
    if (s.linkPeek !== undefined) {
      const p = s.linkPeek;
      if (!object(p) || typeof p.id !== 'string' || !/^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$/iu.test(p.id) ||
          typeof p.url !== 'string' || p.url.length > 4096 || typeof p.title !== 'string' || p.title.length > 240 ||
          !dockBounds(p.bounds) || !dockBounds(p.area) ||
          !['loading','closing','crashed','canGoBack','canGoForward'].every(k => typeof p[k] === 'boolean')) throw new Error('Invalid link preview');
      if (['composed','opening','returning','canSplit','depthReady'].some(k => p[k]!==undefined && typeof p[k]!=='boolean')) throw new Error('Invalid preview presentation');
    }
    if (s.media !== undefined && (!Array.isArray(s.media) || s.media.length > 3)) throw new Error('Invalid media players');
    for (const m of s.media ?? []) {
      if (!object(m) || typeof m.id !== 'string' || m.id.length !== 36 || typeof m.title !== 'string' || m.title.length > 240 ||
          typeof m.artist !== 'string' || m.artist.length > 240 || !['playing','video','muted'].every(k => typeof m[k] === 'boolean') ||
          !['time','duration'].every(k => typeof m[k] === 'number' && Number.isFinite(m[k]) && (m[k] as number) >= 0 && (m[k] as number) <= 1e7))
        throw new Error('Invalid media player state');
      if (['previous', 'next', 'pipAvailable', 'seekable', 'shuffle'].some(k => m[k] !== undefined && typeof m[k] !== 'boolean') ||
          (m.repeat !== undefined && m.repeat !== 'off' && m.repeat !== 'all' && m.repeat !== 'one') ||
          (m.artwork !== undefined && (typeof m.artwork !== 'string' || !m.artwork.startsWith('data:image/png;base64,') || m.artwork.length > 140000)))
        throw new Error('Invalid media session');
    }
    if (s.splitView !== undefined && !validSplitView(s.splitView)) throw new Error('Invalid split view');
    if (s.shortcutLabels !== undefined && (!object(s.shortcutLabels) || Object.keys(s.shortcutLabels).length > 64 ||
        Object.values(s.shortcutLabels).some(value => typeof value !== 'string' || value.length > 80))) throw new Error('Invalid shortcut labels');
    if (s.windowKind !== undefined && s.windowKind !== 'workspace' && s.windowKind !== 'standalone') throw new Error('Invalid window kind');
    if (s.littleWindow !== undefined) {
      const little = s.littleWindow;
      if (s.windowKind !== 'standalone' || s.privateWindow || !object(little) || typeof little.preferredSpace !== 'string' ||
          ![0, 36].includes(little.preferredSpace.length) || !Array.isArray(little.destinations) || little.destinations.length > 24 ||
          little.destinations.some(item => !object(item) || typeof item.id !== 'string' || item.id.length !== 36 ||
            typeof item.name !== 'string' || !item.name || item.name.length > 80 || typeof item.sameProfile !== 'boolean')) {
        throw new Error('Invalid Little Sol destinations');
      }
    }
    for (const field of ['windowClosing', 'activeCrashed', 'sidebarResizing']) if (s[field] !== undefined && typeof s[field] !== 'boolean') throw new Error('Invalid page lifecycle state');
    if (s.lifecycleMode !== undefined && (typeof s.lifecycleMode !== 'string' || !['full', 'restore', 'hold', 'manual'].includes(s.lifecycleMode))) throw new Error('Invalid lifecycle probe mode');
    for (const field of ['lifecycleArmedCount', 'lifecycleInspections', 'windowCloseCancelled']) if (s[field] !== undefined && !integer(s[field])) throw new Error('Invalid lifecycle counter');
    if (s.addressRequest !== undefined && !integer(s.addressRequest)) throw new Error('Invalid address focus request');
    if (s.privateWindow !== undefined && s.privateWindow !== true) throw new Error('Invalid private window flag');
    if (s.sidebarAddressBar !== undefined && typeof s.sidebarAddressBar !== 'boolean') throw new Error('Invalid address bar preference');
    if (s.developerPage !== undefined && typeof s.developerPage !== 'boolean') throw new Error('Invalid developer page flag');
    if (s.backdrop !== undefined && s.backdrop !== 'mica' && s.backdrop !== 'acrylic') throw new Error('Invalid backdrop');
    if (s.backdropTint !== undefined && (s.backdrop === undefined || !validBackdropTint(s.backdropTint))) throw new Error('Invalid backdrop tint');
    if (s.pinnedExtensions !== undefined && (!Array.isArray(s.pinnedExtensions) || s.pinnedExtensions.length > 12 || s.pinnedExtensions.some(e => {
        const v = e as Record<string, unknown>;
        return typeof v !== 'object' || !v || typeof v.id !== 'string' || !/^[a-p]{32}$/.test(v.id) || typeof v.name !== 'string' || v.name.length > 80 ||
          (v.icon !== undefined && (typeof v.icon !== 'string' || !v.icon.startsWith('data:image/png;base64,') || v.icon.length > 65536));
      }))) throw new Error('Invalid pinned extensions');
    if (s.sidebarRequest !== undefined && (typeof s.sidebarRequest !== 'object' || !s.sidebarRequest || !integer((s.sidebarRequest as { id?: unknown }).id) ||
        !['newSpace', 'newSpaceFromLibrary', 'editSpace', 'newFolder'].includes((s.sidebarRequest as { action?: unknown }).action as string))) throw new Error('Invalid sidebar request');
    if (s.popupCount !== undefined && !integer(s.popupCount)) throw new Error('Invalid popup count');
    if (s.windowMaximized !== undefined && typeof s.windowMaximized !== 'boolean') throw new Error('Invalid window state');
    if (s.downloadsStarted !== undefined && !integer(s.downloadsStarted)) throw new Error('Invalid downloads counter');
    if (s.downloads !== undefined) {
      const bytes = (v: unknown, min: number) => typeof v === 'number' && Number.isFinite(v) && Number.isInteger(v) && v >= min && v <= Number.MAX_SAFE_INTEGER;
      if (!Array.isArray(s.downloads) || s.downloads.length > 30) throw new Error('Invalid downloads');
      const seen = new Set<number>();
      for (const d of s.downloads as unknown[]) {
        if (!object(d) || !integer(d.id) || seen.has(d.id) || typeof d.name !== 'string' || !d.name || d.name.length > 260
          || typeof d.origin !== 'string' || d.origin.length > 120
          || typeof d.state !== 'string' || !['in_progress', 'paused', 'complete', 'canceled', 'interrupted'].includes(d.state)
          || !bytes(d.received, 0) || !bytes(d.total, -1) || !bytes(d.speed, 0)) throw new Error('Invalid download item');
        seen.add(d.id);
      }
    }
    if (s.notice !== undefined && (typeof s.notice !== 'string' || s.notice.length > 240 || !integer(s.noticeId))) throw new Error('Invalid notice');
    if (s.translationPending !== undefined && s.translationPending !== true) throw new Error('Invalid translation check');
    if (s.translationOffer !== undefined) {
      const offer = s.translationOffer;
      if (!object(offer) || !integer(offer.id) || offer.id <= 0 || offer.id > 2147483647 ||
          !validTranslationLanguage(offer.to) || (offer.from !== '' && !validTranslationLanguage(offer.from)) ||
          (offer.phase === 'offer' && (!offer.from || offer.from === offer.to)) ||
          typeof offer.toolbar !== 'boolean' || !validTranslationProgress(offer.download) ||
          (offer.automatic !== undefined && (offer.automatic !== true || offer.phase !== 'offer' || !offer.toolbar)) ||
          typeof offer.phase !== 'string' || !['offer', 'working', 'translated', 'original', 'error'].includes(offer.phase))
        throw new Error('Invalid page translation offer');
    }
    if (s.shellExtensions !== undefined && (!Number.isSafeInteger(s.shellExtensions) || (s.shellExtensions as number) < -1)) throw new Error('Invalid shell extension count');
    if (s.sidebarWidth !== undefined && (!integer(s.sidebarWidth) || s.sidebarWidth < 150 || s.sidebarWidth > 480)) throw new Error('Invalid sidebar width');
    if (s.sidebarBackground !== undefined && !validSidebarBackground(s.sidebarBackground)) throw new Error('Invalid sidebar background geometry');
    if (s.devTools !== undefined && !validDevTools(s.devTools)) throw new Error('Invalid developer tools layout');
    if (s.devicePreview !== undefined && !validDevicePreview(s.devicePreview)) throw new Error('Invalid device preview');
    if (s.theme !== undefined && !validTheme(s.theme)) throw new Error('Invalid theme');
    if (s.profiles !== undefined && (!validProfiles(s.profiles) || !s.profiles.some(profile => profile.id === s.activeProfile)))
      throw new Error('Invalid browsing profiles');
    if (s.spaces !== undefined) {
      if (!Array.isArray(s.spaces) || s.spaces.length < (s.windowKind === 'standalone' ? 0 : 1) || s.spaces.length > 24) throw new Error('Invalid spaces');
      const seen = new Set<string>();
      for (const v of s.spaces as unknown[]) {
        if (!object(v) || typeof v.id !== 'string' || v.id.length !== 36 || seen.has(v.id) || !validSpaceName(v.name)
          || !validSpaceIcon(v.icon) || !integer(v.position)
          || !integer(v.hue) || (v.hue as number) > 359 || !integer(v.intensity) || (v.intensity as number) > 160) throw new Error('Invalid space');
        seen.add(v.id);
        if (v.profileId !== undefined && (!validProfileId(v.profileId) ||
          (s.profiles && !s.profiles.some(profile => profile.id === v.profileId)))) throw new Error('Invalid space profile');
      }
      if (typeof s.activeSpace !== 'string' || (s.windowKind !== 'standalone' && !seen.has(s.activeSpace))) throw new Error('Invalid active space');
    }
    if (typeof s.sidebarVisible !== 'boolean' || (s.libraryOpen !== undefined && typeof s.libraryOpen !== 'boolean') ||
        (s.librarySection !== undefined && s.librarySection !== 'archive' && s.librarySection !== 'spaces' && s.librarySection !== 'downloads' && s.librarySection !== 'routes' && s.librarySection !== 'boosts' && s.librarySection !== 'easels') || !object(s.contentBounds)
      || !integer(s.contentBounds.x) || !integer(s.contentBounds.y)
      || !integer(s.contentBounds.width) || s.contentBounds.width < 1
      || !integer(s.contentBounds.height) || s.contentBounds.height < 1) throw new Error('Invalid workspace layout');
    if (s.newTabRequest !== undefined && !integer(s.newTabRequest)) throw new Error('Invalid new-tab event');
    if (s.schemaVersion !== 2 || !integer(s.treeRevision) || typeof s.ready !== 'boolean' || typeof s.error !== 'string'
      || typeof s.activeId !== 'string' || typeof s.url !== 'string' || typeof s.isLoading !== 'boolean'
      || !Array.isArray(s.nodes) || s.nodes.length > 10000) throw new Error('Invalid workspace snapshot');
    const ids = new Map<string, Record<string, unknown>>();
    for (const n of s.nodes as unknown[]) {
      if (object(n) && n.crashed !== undefined && typeof n.crashed !== 'boolean') throw new Error('Invalid crashed page state');
      if (object(n) && n.developerPage !== undefined && typeof n.developerPage !== 'boolean') throw new Error('Invalid developer tab flag');
      if (object(n) && (['mediaCamera', 'mediaMicrophone', 'muted', 'audible', 'mediaPlaying'].some(k => n[k] !== undefined && typeof n[k] !== 'boolean') ||
          (n.mediaService !== undefined && !isProtectedMediaService(n.mediaService)))) throw new Error('Invalid media state');
      if (object(n) && !validSplitMembership(n)) throw new Error('Invalid split membership');
      if (object(n) && n.archivedAt !== undefined && !(typeof n.archivedAt === 'number' && Number.isSafeInteger(n.archivedAt) && n.archivedAt >= 0)) throw new Error('Invalid archive time');
      if (object(n) && n.pageTitle !== undefined && (typeof n.pageTitle !== 'string' || n.pageTitle.length > 240)) throw new Error('Invalid page title');
      if (object(n) && n.customTitle !== undefined && typeof n.customTitle !== 'boolean') throw new Error('Invalid custom title');
      if (object(n) && n.folderIcon !== undefined && (n.kind !== 'folder' || !validFolderIcon(n.folderIcon) || n.folderIcon === '')) throw new Error('Invalid folder icon');
      if (object(n) && n.liveFolder !== undefined && (n.kind !== 'folder' || n.folderIcon !== 'live-github' || !validLiveFolder(n.liveFolder))) throw new Error('Invalid Live Folder');
      if (object(n) && n.space !== undefined && (typeof n.space !== 'string' || (n.space !== '' && n.space.length !== 36))) throw new Error('Invalid node space');
      // Only our own cached-icon address; never a remote or script-bearing URL.
      if (object(n) && n.favicon !== undefined && !isFaviconUrl(n.favicon)) throw new Error('Invalid favicon');
      if (object(n) && n.peekFavicon !== undefined && !isFaviconUrl(n.peekFavicon)) throw new Error('Invalid preview icon');
      if (object(n) && ((n.peek !== undefined && typeof n.peek !== 'boolean') || (n.peekTitle !== undefined && (typeof n.peekTitle !== 'string' || n.peekTitle.length > 240))))
        throw new Error('Invalid preview state');
      if (!object(n) || typeof n.id !== 'string' || n.id.length !== 36 || ids.has(n.id)
        || typeof n.parentId !== 'string' || typeof n.kind !== 'string' || !['folder', 'tab'].includes(n.kind)
        || typeof n.title !== 'string' || typeof n.url !== 'string' || !integer(n.position)
        || typeof n.pinned !== 'boolean' || typeof n.expanded !== 'boolean' || typeof n.live !== 'boolean'
        || typeof n.favorite !== 'boolean' || typeof n.archived !== 'boolean' || typeof n.currentUrl !== 'string'
        || typeof n.closing !== 'boolean' || (n.xBadgeHidden !== undefined && typeof n.xBadgeHidden !== 'boolean') || (n.keepLoaded !== undefined && typeof n.keepLoaded !== 'boolean')
        || (n.kind === 'folder' && (!n.pinned || n.favorite || n.archived))
        || (n.parentId && (!n.pinned || n.favorite || n.archived))
        || (n.favorite && (!n.pinned || n.archived)) || (n.archived && (n.pinned || n.favorite))) throw new Error('Invalid tree node');
      ids.set(n.id, n);
    }
    for (const node of ids.values()) {
      let current: Record<string, unknown> | undefined = node;
      const visited = new Set<string>();
      while (current) {
        const id = current.id as string;
        if (visited.has(id) || visited.size >= 64) throw new Error('Invalid tree ancestry');
        visited.add(id);
        const parent = current.parentId as string;
        if (parent && (!ids.has(parent) || ids.get(parent)?.kind !== 'folder')) throw new Error('Invalid tree parent');
        current = parent ? ids.get(parent) : undefined;
      }
    }
    if ([...ids.values()].filter(n => n.favorite).length > 12) throw new Error('Too many favorites');
    if (s.activeId && (!ids.has(s.activeId) || ids.get(s.activeId)?.kind !== 'tab' || ids.get(s.activeId)?.archived)) throw new Error('Invalid active tab');
  }
  return s as Snapshot;
}

const splitPresets: readonly string[] = ['columns', 'rows', 'main-left', 'main-top', 'grid'];
const splitId = (value: unknown) => typeof value === 'string' && value.length === 36;
/** A row's Split View fields: an anchor id, 2-4 distinct pages that include it, a name, a flag. */
function validSplitMembership(n: Record<string, unknown>): boolean {
  if (n.splitAnchor === undefined) return n.splitPanes === undefined && n.splitTitle === undefined && n.splitHidden === undefined;
  const panes = n.splitPanes;
  return splitId(n.splitAnchor) && Array.isArray(panes) && panes.length >= 2 && panes.length <= 4 && panes.every(splitId) &&
    new Set(panes).size === panes.length && panes.includes(n.splitAnchor) &&
    typeof n.splitTitle === 'string' && n.splitTitle.length <= 240 && typeof n.splitHidden === 'boolean';
}
/** The split on screen: 2-4 panes with real bounds, dividers addressed by a short path, a known preset list. */
function validSplitView(v: unknown): boolean {
  if (!object(v) || !splitId(v.anchor) || !splitId(v.focused) || typeof v.expanded !== 'string' || (v.expanded !== '' && !splitId(v.expanded)) ||
      typeof v.resizing !== 'boolean' || typeof v.linked !== 'boolean' || typeof v.canAdd !== 'boolean' ||
      typeof v.layout !== 'string' || v.layout.length > 128 || !/^[hv0-9(),*]+$/u.test(v.layout) ||
      !Array.isArray(v.presets) || v.presets.length > 5 || v.presets.some(p => typeof p !== 'string' || !splitPresets.includes(p)) ||
      !Array.isArray(v.panes) || v.panes.length < 2 || v.panes.length > 4 || !Array.isArray(v.dividers) || v.dividers.length > 4) return false;
  if (v.panes.some(p => !object(p) || !splitId(p.id) || !dockBounds(p.bounds) ||
        (p.devTools !== undefined && !validDevTools(p.devTools)) ||
        (p.devicePreview !== undefined && !validDevicePreview(p.devicePreview)) ||
        (object(p.devTools) && object(p.devicePreview) && p.devTools.id !== p.devicePreview.id) ||
        typeof p.canGoBack !== 'boolean' || typeof p.canGoForward !== 'boolean' || typeof p.loading !== 'boolean' ||
        typeof p.borderColor !== 'string' || !/^#[0-9a-f]{6}$/iu.test(p.borderColor))) return false;
  if (new Set(v.panes.map(p => (p as Record<string, unknown>).id)).size !== v.panes.length) return false;
  if (v.leaving !== undefined && !v.panes.some(p => (p as Record<string, unknown>).id === v.leaving)) return false;
  return v.dividers.every(d => object(d) && Array.isArray(d.path) && d.path.length <= 3 && d.path.every(i => integer(i) && i >= 0 && i < 4) &&
    integer(d.index) && d.index >= 0 && d.index < 3 && (d.axis === 'h' || d.axis === 'v') && typeof d.cross === 'boolean' &&
    integer(d.share) && d.share >= 0 && d.share <= 100 && dockBounds(d.bounds));
}
