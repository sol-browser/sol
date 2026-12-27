import { integrationSettingsCatalog, unlistedIntegrations } from '../../../packages/browser-contracts/src/integration-settings.ts';
import type { BrowserPreferences } from '../../../packages/browser-contracts/src/index.ts';
import type { MessageId } from './i18n.ts';

// Every setting, in the order the pages show them. What has a place closer to its use (the browser
// menu, Library, site controls) is not repeated here. The pages, the search and
// "Reset section" are all drawn from this list, so a setting cannot be on a page and
// missing from the search (tests/settings-page.test.mjs).
export type PageId = 'general' | 'startup' | 'downloads' | 'links' | 'tabs' | 'appearance' | 'search' | 'siteSearch' | 'blocker'
  | 'languages' | 'profiles' | 'sync' | 'import' | 'integrations' | 'protectedMedia' | 'keyboard' | 'releases';
export type SectionId = 'general' | 'tabs' | 'appearance' | 'search' | 'blocker' | 'languages' | 'profiles' | 'integrations'
  | 'protectedMedia' | 'keyboard' | 'releases';
export type SettingsSection = { id: SectionId; title: MessageId; pages: readonly PageId[] };

/** The sidebar. Only a section with several pages opens; small things are rows on a page, not items here. */
export const settingsSections: readonly SettingsSection[] = [
  { id: 'general', title: 'settings.category.browser', pages: ['general', 'startup', 'downloads', 'links'] },
  { id: 'tabs', title: 'settings.section.tabs', pages: ['tabs'] },
  { id: 'appearance', title: 'settings.section.appearance', pages: ['appearance'] },
  { id: 'search', title: 'settings.section.search', pages: ['search', 'siteSearch'] },
  { id: 'blocker', title: 'settings.section.blocker', pages: ['blocker'] },
  { id: 'languages', title: 'settings.category.languages', pages: ['languages'] },
  { id: 'profiles', title: 'settings.category.data', pages: ['profiles', 'sync', 'import'] },
  { id: 'integrations', title: 'settings.category.integrations', pages: ['integrations'] },
  { id: 'protectedMedia', title: 'settings.category.protected', pages: ['protectedMedia'] },
  { id: 'keyboard', title: 'settings.section.keyboard', pages: ['keyboard'] },
  { id: 'releases', title: 'settings.category.about', pages: ['releases'] },
];
export const pageTitles: Record<PageId, MessageId> = {
  general: 'settings.section.general', startup: 'settings.section.startup', downloads: 'settings.section.downloads', links: 'settings.group.littleSol',
  tabs: 'settings.section.tabs', appearance: 'settings.section.appearance', search: 'settings.preference.searchEngine', siteSearch: 'settings.site.title',
  blocker: 'settings.section.blocker', languages: 'settings.category.languages', profiles: 'settings.section.profiles',
  sync: 'settings.section.sync', import: 'settings.section.import',
  integrations: 'settings.category.integrations', protectedMedia: 'settings.category.protected', keyboard: 'settings.section.keyboard',
  releases: 'settings.category.about',
};
export const sectionOf = (page: PageId) => settingsSections.find(section => section.pages.includes(page))!;

type Preference = keyof BrowserPreferences;
export type SettingEntry = {
  id: string; page: PageId;
  /** The heading above the group of rows. Consecutive entries with the same one share a group. */
  group?: MessageId;
  title: MessageId | { name: string };
  detail?: MessageId;
  /** Other words people look for, English and Ukrainian (never shown). */
  words: string;
  /** The preference it changes, with the value it starts at: a changed one can be reset. */
  preference?: { key: Preference; standard: string | number | boolean };
  /** Part of a form or a list on its page: search shows a button that goes there. */
  elsewhere?: true;
};

export const settingsCatalog: readonly SettingEntry[] = [
  { id: 'defaultBrowser', page: 'general', title: 'settings.default.title', words: 'windows default apps make default за замовчуванням головний' },
  { id: 'clock', page: 'general', group: 'settings.group.dateTime', title: 'settings.clock.title', detail: 'settings.clock.description',
    words: 'clock 12 24 hour am pm date годинник година дата', preference: { key: 'clock', standard: 'system' } },
  { id: 'developerMode', page: 'general', group: 'settings.group.development', title: 'settings.preference.developerMode', detail: 'settings.preference.developerModeShort',
    words: 'localhost devtools programming port розробка порт', preference: { key: 'developerMode', standard: true } },

  { id: 'startup', page: 'startup', title: 'settings.preference.startupTitle', words: 'startup launch restore session homepage new tab page address запуск відновити домашня сторінка',
    preference: { key: 'startup', standard: 'restore' } },

  { id: 'downloadDirectory', page: 'downloads', title: 'settings.preference.saveTo', detail: 'settings.preference.folderDetail',
    words: 'download folder directory location path тека шлях', preference: { key: 'downloadDirectory', standard: '' } },
  { id: 'askDownload', page: 'downloads', title: 'settings.preference.askLocation', detail: 'settings.preference.askLocationDetail',
    words: 'prompt save as filename зберегти як', preference: { key: 'askDownload', standard: false } },

  { id: 'littleSolHotkey', page: 'links', title: 'settings.preference.littleHotkey', detail: 'settings.preference.littleHotkeyDetail',
    words: 'little sol hotkey tray background small window мале вікно гаряча клавіша фон', preference: { key: 'littleSolHotkey', standard: true } },
  { id: 'littleSolClick', page: 'links', title: 'settings.preference.littleClick',
    words: 'little sol modifier small window мале вікно', preference: { key: 'littleSolClick', standard: true } },

  { id: 'autoArchiveHours', page: 'tabs', group: 'settings.group.today', title: 'settings.preference.archiveAfter', detail: 'settings.preference.autoArchiveShort',
    words: 'auto archive close idle inactive old tabs hours закрити старі неактивні години архів', preference: { key: 'autoArchiveHours', standard: 12 } },
  { id: 'unloadMinutes', page: 'tabs', group: 'settings.group.today', title: 'settings.preference.unloadAfter', detail: 'settings.preference.unloadShort',
    words: 'unload discard sleep suspend idle inactive ram memory saver пам’ять сон неактивні оперативна', preference: { key: 'unloadMinutes', standard: 60 } },
  { id: 'preloadOnHover', page: 'tabs', group: 'settings.group.today', title: 'settings.preference.preloadHover', detail: 'settings.preference.preloadHoverShort',
    words: 'preload faster speed pinned favorites швидше закріплені улюблене', preference: { key: 'preloadOnHover', standard: true } },
  { id: 'autoPictureInPicture', page: 'tabs', group: 'settings.preference.pipHeading', title: 'settings.preference.autoPip', detail: 'settings.preference.autoPipShort',
    words: 'pip video floating window відео плаваюче вікно', preference: { key: 'autoPictureInPicture', standard: false } },
  { id: 'pipButton', page: 'tabs', group: 'settings.preference.pipHeading', title: 'settings.preference.pip', detail: 'settings.preference.pipShort',
    words: 'pip video button floating window відео плаваюче вікно', preference: { key: 'pipButton', standard: true } },

  { id: 'sidebarAddressBar', page: 'appearance', group: 'settings.group.layout', title: 'settings.appearance.addressBar', detail: 'settings.appearance.addressBarDetail',
    words: 'toolbar top bar sidebar layout url position розташування панель інструментів', preference: { key: 'sidebarAddressBar', standard: false } },
  { id: 'backdrop', page: 'appearance', group: 'settings.appearance.background', title: 'settings.appearance.material', detail: 'settings.appearance.backgroundDetail',
    words: 'transparency transparent blur glass mica acrylic solid прозорість прозорий розмиття скло', preference: { key: 'backdrop', standard: 'none' } },
  { id: 'backdropTint', page: 'appearance', group: 'settings.appearance.background', title: 'settings.appearance.transparency', detail: 'settings.appearance.transparencyDetail',
    words: 'opacity tint blur glass mica acrylic непрозорість розмиття скло' },

  { id: 'searchEngine', page: 'search', title: 'settings.preference.searchEngine', detail: 'settings.preference.searchEngineDetail',
    words: 'google bing duckduckgo brave default search address bar адресний рядок', preference: { key: 'searchEngine', standard: 'google' } },
  { id: 'searchSuggestions', page: 'search', title: 'settings.preference.suggestions', detail: 'settings.preference.suggestionsDetail',
    words: 'autocomplete completions privacy автодоповнення приватність', preference: { key: 'searchSuggestions', standard: true } },

  { id: 'siteSearchActivation', page: 'siteSearch', title: 'settings.site.key', detail: 'settings.site.keyDetail',
    words: 'site search space tab key пробіл', preference: { key: 'siteSearchActivation', standard: 'spaceOrTab' } },
  { id: 'siteSearches', page: 'siteSearch', title: 'settings.site.title', detail: 'settings.site.activeDetail', elsewhere: true,
    words: 'custom search engine keyword shortcut youtube wikipedia ключове слово вікіпедія своя пошукова' },

  { id: 'contentBlocker', page: 'blocker', title: 'settings.blocker.title', detail: 'settings.blocker.detail',
    words: 'adblock ublock origin ads trackers privacy adblocker реклама приватність блокування', preference: { key: 'contentBlocker', standard: true } },
  { id: 'blockerWait', page: 'blocker', title: 'settings.blocker.wait', detail: 'settings.blocker.waitDetail', elsewhere: true, words: 'adblock ublock startup first page запуск' },
  { id: 'blockerLists', page: 'blocker', title: 'settings.blocker.lists', elsewhere: true, words: 'adblock ublock easylist filters subscriptions cookie banners підписки банери' },
  { id: 'blockerTrusted', page: 'blocker', title: 'settings.blocker.trusted', detail: 'settings.blocker.trustedDetail', elsewhere: true,
    words: 'adblock allowlist whitelist exceptions білий список винятки' },
  { id: 'blockerRules', page: 'blocker', title: 'settings.blocker.own', detail: 'settings.blocker.ownDetail', elsewhere: true, words: 'adblock custom filters my rules власні фільтри' },

  { id: 'interfaceLanguage', page: 'languages', title: 'settings.language.title', detail: 'settings.language.restart',
    words: 'english ukrainian locale translation англійська українська', preference: { key: 'interfaceLanguage', standard: 'system' } },
  { id: 'translationTarget', page: 'languages', group: 'translation.title', title: 'settings.translation.target',
    words: 'translate language переклад перекладати', preference: { key: 'translationTarget', standard: 'system' } },
  { id: 'translationOffers', page: 'languages', group: 'translation.title', title: 'settings.translation.offers',
    words: 'translate automatically prompt автоматичний переклад', preference: { key: 'translationOffers', standard: true } },
  { id: 'translationKnownLanguages', page: 'languages', group: 'translation.title', title: 'settings.translation.known', detail: 'settings.translation.knownDetail',
    words: 'never translate не перекладати' },
  { id: 'translationExcludedSites', page: 'languages', group: 'translation.title', title: 'settings.translation.excluded', words: 'never translate exceptions не перекладати винятки' },

  { id: 'profiles', page: 'profiles', title: 'settings.section.profiles', detail: 'settings.profile.description', elsewhere: true,
    words: 'accounts cookies work personal create delete rename акаунти робота особистий створити видалити' },
  { id: 'sync', page: 'sync', title: 'settings.section.sync', detail: 'settings.sync.detail', elsewhere: true,
    words: 'cloud devices onedrive dropbox google drive passphrase backup хмара пристрої резервна копія фраза' },
  { id: 'importBrowser', page: 'import', title: 'settings.import.browser', detail: 'settings.description.import', elsewhere: true,
    words: 'chrome edge zen arc bookmarks history cookies passwords migrate закладки історія перенести' },
  { id: 'importFile', page: 'import', title: 'import.file', detail: 'import.fileWarning', elsewhere: true, words: 'csv html bookmarks passwords закладки паролі' },

  ...integrationSettingsCatalog.filter(({ id }) => !unlistedIntegrations.includes(id)).map(({ id, name }): SettingEntry => ({
    id: `integration.${id}`, page: 'integrations', group: 'settings.integration.services', title: { name }, detail: `settings.integration.${id}`,
    words: 'integration service connected інтеграція сервіс' })),
  { id: 'notesProvider', page: 'integrations', group: 'settings.group.notes', title: 'settings.notes.title', detail: 'settings.notes.description',
    words: 'google docs word new note document нова нотатка документ' },

  { id: 'protectedMedia', page: 'protectedMedia', title: 'settings.protected.title', elsewhere: true,
    words: 'drm widevine playready protected content netflix spotify streaming experimental захищений вміст стримінг' },

  { id: 'spaceShortcutsAlt', page: 'keyboard', group: 'settings.group.spaces', title: 'settings.preference.keyboardSpaces', detail: 'settings.preference.keyboardSpacesHint',
    words: 'space shortcuts ctrl alt number простір цифри', preference: { key: 'spaceShortcutsAlt', standard: false } },
  { id: 'littleSolBinding', page: 'keyboard', group: 'settings.preference.keyboardTitle', title: 'settings.preference.keyboardLittleSol',
    words: 'little sol hotkey global shortcut глобальне скорочення гаряча клавіша' },
  { id: 'shortcuts', page: 'keyboard', group: 'settings.preference.keyboardTitle', title: 'settings.preference.keyboardTitle', detail: 'settings.preference.keyboardDetail', elsewhere: true,
    words: 'keybindings hotkeys keys reset гарячі клавіші комбінації скинути' },

  { id: 'version', page: 'releases', title: 'settings.version.title', words: 'version about chromium update release notes changelog what’s new версія оновлення що нового' },
];
