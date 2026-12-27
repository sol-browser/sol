import { useEffect, useState } from 'react';
import { useIntl } from 'react-intl';
import { ArrowUpRight, Check, FolderOpen } from 'lucide-react';
import { BACKDROP_TINT, integrationEnabled, type Backdrop, type BrowserPreferences, type Clock, type InterfaceLanguage,
  type SettingsCommand } from '../../../packages/browser-contracts/src';
import { useMessages, type MessageId } from './i18n';
import { resolveNavigationInput, searchEngines } from './navigation-input';
import { translationLanguageName } from './TranslationPanel';
import { Segments, Select, SettingRow, Slider, Switch } from './SettingControls';
import { settingsCatalog, type SettingEntry } from './settings-catalog';
import { useSettings, type SettingsState } from './settings-context';
import { LittleSolShortcut } from './LittleSolShortcut';

const entries = new Map(settingsCatalog.map(entry => [entry.id, entry]));

/** The value a preference setting has now (its standard one until the person chooses). */
function current(entry: SettingEntry, preferences?: BrowserPreferences) {
  return (entry.preference && preferences?.[entry.preference.key]) ?? entry.preference?.standard;
}
/** Undoes the person's choice for |id|, or undefined when the value is the standard one. */
function resetFor(entry: SettingEntry, { preferences, set, action, disabled }: SettingsState): (() => void) | undefined {
  const preference = entry.preference;
  if (!preference || !preferences || disabled || current(entry, preferences) === preference.standard) return undefined;
  if (preference.key === 'downloadDirectory') return () => void action({ method: 'settings.resetDownloadFolder' });
  return () => set(entry.id, preference.key, preference.standard as never);
}
export function resettable(state: SettingsState, page: string) {
  return settingsCatalog.filter(entry => entry.page === page).map(entry => resetFor(entry, state)).filter(reset => !!reset);
}
/** Settings that are there only sometimes: without them a page and the search skip the row. */
export function settingAvailable(id: string, { preferences }: SettingsState) {
  if (id === 'translationExcludedSites') return !!preferences?.translationExcludedSites?.length;
  if (['blockerWait', 'blockerLists', 'blockerTrusted', 'blockerRules'].includes(id)) return preferences?.contentBlocker ?? true;
  return true;
}

function useEntry(id: string) {
  const t = useMessages();
  const state = useSettings(), entry = entries.get(id)!;
  const title = typeof entry.title === 'string' ? t(entry.title) : entry.title.name;
  return { t, state, entry, title, reset: resetFor(entry, state),
    row: { id, title, detail: entry.detail && t(entry.detail), reset: resetFor(entry, state) } };
}
function PreferenceSwitch({ id }: { id: string }) {
  const { state, entry, row, title } = useEntry(id);
  return <SettingRow {...row}><Switch label={title} checked={current(entry, state.preferences) === true} disabled={state.disabled}
    onChange={checked => state.set(id, entry.preference!.key, checked as never)} /></SettingRow>;
}

function DefaultBrowser() {
  const { t, state: { data, busy, action, refresh, picked, flash } } = useEntry('defaultBrowser');
  const [opened, setOpened] = useState(false);
  const status = data?.defaultBrowser, mine = status?.isDefault === true;
  const title: MessageId = mine ? 'settings.default.active' : status?.isDefault === false ? 'settings.default.inactive' : 'settings.default.title';
  return <div className="setting-hero" data-setting="defaultBrowser" data-picked={picked === 'defaultBrowser' || undefined} data-flash={flash === 'defaultBrowser' || undefined}>
    <div className="setting-text">
      <div className="setting-name">{mine && <Check size={16} />}<span>{t(title)}</span></div>
      <div className="setting-detail">{t(mine ? 'settings.default.activeDescription' : 'settings.default.description')}</div>
      {status && !status.installed && <div className="setting-detail">{t('settings.default.install')}</div>}
      {status?.isDefault === null && <div className="setting-detail">{t('settings.default.unknown')}</div>}
      {opened && !mine && <div className="setting-detail" role="status">{t('settings.default.opened')}</div>}
    </div>
    <div className="setting-control">
      <button type="button" className="settings-text" disabled={busy} onClick={refresh}>{t('settings.default.check')}</button>
      <button type="button" className={mine ? 'settings-secondary' : 'settings-primary'} disabled={busy || !status?.installed}
        onClick={() => void action({ method: 'settings.makeDefault' }).then(() => setOpened(true))}>
        {t(mine ? 'settings.default.manage' : 'settings.default.make')}<ArrowUpRight size={15} /></button>
    </div>
  </div>;
}
function ClockFormat() {
  const { t, state, row, title } = useEntry('clock');
  return <SettingRow {...row}><Segments<Clock> id="clock-format" label={title} value={state.preferences?.clock ?? 'system'} disabled={state.disabled}
    options={[{ value: 'system', label: t('settings.language.system') }, { value: '12', label: '2:30 PM' }, { value: '24', label: '14:30' }]}
    onChange={value => state.set('clock', 'clock', value)} /></SettingRow>;
}
function Startup() {
  const { t, state, title, reset } = useEntry('startup');
  const { preferences, disabled, set, setError, picked, flash, errors } = state;
  const saved = preferences?.homepage ?? '', mode = preferences?.startup ?? 'restore';
  const [homepage, setHomepage] = useState(saved);
  useEffect(() => setHomepage(saved), [saved]);
  const choices = [
    ['restore', 'settings.preference.startupRestore', 'settings.preference.startupRestoreDetail'],
    ['newTab', 'settings.preference.startupNewTab', 'settings.preference.startupNewTabDetail'],
    ['homepage', 'settings.preference.startupHomepage', 'settings.preference.startupHomepageDetail'],
  ] as const;
  return <div data-setting="startup" data-picked={picked === 'startup' || undefined} data-flash={flash === 'startup' || undefined}>
    <SettingRow title={title} detail={t('settings.preference.startupNote')} reset={reset} />
    <div role="radiogroup" aria-label={title}>{choices.map(([value, name, detail]) => <label key={value} className="setting-radio">
      <input type="radio" name="startup" value={value} checked={mode === value} disabled={disabled} onChange={() => set('startup', 'startup', value)} />
      <strong>{t(name)}</strong><small>{t(detail)}</small></label>)}</div>
    {mode === 'homepage' && <form className="setting-homepage" onSubmit={event => {
      event.preventDefault();
      try {
        const address = resolveNavigationInput(homepage);
        if (address.search || !/^https?:\/\//iu.test(address.url)) throw new Error('Not a website address');
        setHomepage(address.url); setError('');
        set('startup', 'homepage', address.url);
      } catch { setError(t('settings.preference.homepageError')); }
    }}><input id="startup-homepage" type="text" inputMode="url" aria-label={t('settings.preference.homepage')} value={homepage} maxLength={4096}
        disabled={disabled} placeholder="example.com" required spellCheck={false} autoCapitalize="none" autoCorrect="off" onChange={event => setHomepage(event.target.value)} />
      <button type="submit" className="settings-secondary" disabled={disabled || homepage === saved}>{t('common.save')}</button></form>}
    {errors.startup && <p className="setting-error" role="alert">{errors.startup}</p>}
  </div>;
}
function DownloadFolder() {
  const { t, state: { preferences, disabled, busy, action }, row } = useEntry('downloadDirectory');
  const folder = preferences?.downloadDirectory || t('settings.preference.systemFolder');
  return <SettingRow {...row} detail={<><span className="setting-path" title={folder}><FolderOpen size={14} />{folder}</span>{row.detail}</>}>
    <button type="button" className="settings-secondary" disabled={disabled || busy} onClick={() => void action({ method: 'settings.chooseDownloadFolder' })}>
      {t('settings.preference.changeFolder')}</button></SettingRow>;
}
/** A number chosen from a few named stops, on a slider. */
function Stops({ id, stops, preference }: { id: string; stops: readonly (readonly [number, string])[]; preference: 'autoArchiveHours' | 'unloadMinutes' }) {
  const { state, entry, row, title } = useEntry(id);
  const at = (value: unknown) => Math.max(0, stops.findIndex(([stop]) => stop === value));
  return <SettingRow {...row} wide><Slider label={title} value={at(current(entry, state.preferences))} min={0} max={stops.length - 1}
    standard={at(entry.preference!.standard)} text={index => stops[index][1]} stops={stops.map(([, name]) => name)} disabled={state.disabled}
    onChange={index => state.set(id, preference, stops[index][0])} /></SettingRow>;
}
function AutoArchive() {
  const t = useMessages();
  return <Stops id="autoArchiveHours" preference="autoArchiveHours" stops={[...[12, 24, 48].map(count => [count, t('settings.preference.hours', { count })] as const),
    [168, t('settings.preference.days', { count: 7 })], [0, t('settings.preference.never')]]} />;
}
function UnloadTabs() {
  const t = useMessages();
  return <Stops id="unloadMinutes" preference="unloadMinutes" stops={[...[15, 30].map(count => [count, t('settings.preference.minutes', { count })] as const),
    ...[1, 2, 6].map(count => [count * 60, t('settings.preference.hours', { count })] as const), [0, t('settings.preference.never')]]} />;
}
function AddressBar() {
  const { t, state, row, title } = useEntry('sidebarAddressBar');
  return <SettingRow {...row}><Segments<'top' | 'sidebar'> name="address-bar-layout" label={title} disabled={state.disabled}
    value={state.preferences?.sidebarAddressBar ? 'sidebar' : 'top'} onChange={value => state.set('sidebarAddressBar', 'sidebarAddressBar', value === 'sidebar')}
    options={[{ value: 'top', label: t('settings.appearance.layoutTop') }, { value: 'sidebar', label: t('settings.appearance.layoutSidebar') }]} /></SettingRow>;
}
function BackdropMaterial() {
  const { t, state, row, title } = useEntry('backdrop');
  const chosen = state.preferences?.backdrop ?? 'none', available = !!state.data?.backdrop?.available;
  const note = !available ? 'settings.appearance.requirement' : chosen !== 'none' && !state.data?.backdrop?.active ? 'settings.appearance.restart' : undefined;
  return <SettingRow {...row} detail={<>{row.detail}{note && <strong>{t(note)}</strong>}</>}>
    <Segments<Backdrop> id="window-backdrop" label={title} value={chosen} disabled={state.disabled || !available}
      onChange={value => state.set('backdrop', 'backdrop', value)}
      options={[{ value: 'none', label: t('settings.appearance.solid') }, { value: 'mica', label: 'Mica' }, { value: 'acrylic', label: 'Acrylic' }]} /></SettingRow>;
}
function BackdropTransparency() {
  const { t, state, row, title } = useEntry('backdropTint');
  const material = state.preferences?.backdrop === 'mica' || state.preferences?.backdrop === 'acrylic' ? state.preferences.backdrop : undefined;
  const usable = !!material && !!state.data?.backdrop?.available;
  // Shown as how much of the desktop comes through; saved as the tint over it.
  const key = `${material ?? 'acrylic'}Tint` as const, standard = 100 - BACKDROP_TINT[material ?? 'acrylic'];
  const value = 100 - (state.preferences?.[key] ?? 100 - standard);
  const put = (next: number) => state.set('backdropTint', key, 100 - next);
  return <SettingRow {...row} unavailable={!usable} detail={t(usable ? 'settings.appearance.transparencyDetail' : 'settings.appearance.transparencyUnavailable')}
    reset={usable && !state.disabled && value !== standard ? () => put(standard) : undefined}>
    <Slider id="window-backdrop-tint" label={title} value={value} min={100 - BACKDROP_TINT.max} max={100 - BACKDROP_TINT.min} step={BACKDROP_TINT.step}
      standard={standard} look="transparency" live disabled={state.disabled || !usable} text={percent => `${percent}%`} onChange={put} /></SettingRow>;
}
function SearchEngine() {
  const { state, row, title } = useEntry('searchEngine');
  return <SettingRow {...row}><Select id="search-engine" label={title} value={state.preferences?.searchEngine ?? 'google'} disabled={state.disabled}
    options={(Object.keys(searchEngines) as (keyof typeof searchEngines)[]).map(value => ({ value, label: searchEngines[value].title }))}
    onChange={value => state.set('searchEngine', 'searchEngine', value)} /></SettingRow>;
}
function SiteSearchKey() {
  const { t, state, row, title } = useEntry('siteSearchActivation');
  return <SettingRow {...row}><Segments<'spaceOrTab' | 'tab'> label={title} value={state.preferences?.siteSearchActivation ?? 'spaceOrTab'} disabled={state.disabled}
    options={[{ value: 'spaceOrTab', label: t('settings.site.spaceOrTab') }, { value: 'tab', label: 'Tab' }]}
    onChange={value => state.set('siteSearchActivation', 'siteSearchActivation', value)} /></SettingRow>;
}
function InterfaceLanguageRow() {
  const { t, state, row, title } = useEntry('interfaceLanguage');
  return <SettingRow {...row}><Select<InterfaceLanguage> id="interface-language" label={title} value={state.preferences?.interfaceLanguage ?? 'system'} disabled={state.disabled}
    options={[{ value: 'system', label: t('settings.language.system') }, { value: 'en', label: 'English' }, { value: 'uk', label: 'Українська' }]}
    onChange={value => state.set('interfaceLanguage', 'interfaceLanguage', value)} /></SettingRow>;
}
function useLanguageNames() {
  const { locale } = useIntl();
  const names = new Intl.DisplayNames(locale, { type: 'language' });
  return (codes: readonly string[]) => codes.map(value => ({ value, label: translationLanguageName(names, value) }))
    .sort((a, b) => a.label.localeCompare(b.label, locale));
}
function TranslationTarget() {
  const { t, state, row, title } = useEntry('translationTarget');
  const named = useLanguageNames();
  return <SettingRow {...row}><Select id="translation-target" label={title} value={state.preferences?.translationTarget ?? 'system'} disabled={state.disabled}
    options={[{ value: 'system', label: t('settings.language.system') }, ...named(state.data?.translationLanguages ?? [])]}
    onChange={value => state.set('translationTarget', 'translationTarget', value)} /></SettingRow>;
}
function KnownLanguages() {
  const { t, state, row } = useEntry('translationKnownLanguages');
  const named = useLanguageNames();
  const known = state.preferences?.translationKnownLanguages ?? [];
  const put = (value: string[]) => state.set('translationKnownLanguages', 'translationKnownLanguages', value);
  const others = named((state.data?.translationSourceLanguages ?? []).filter(code => !known.includes(code)));
  return <><SettingRow {...row}><Select id="translation-known-add" label={t('settings.translation.addKnown')} value="" disabled={state.disabled || !others.length}
      options={[{ value: '', label: t('settings.translation.addKnown'), disabled: true }, ...others]} onChange={code => put([...known, code])} /></SettingRow>
    {named(known).map(({ value, label }) => <SettingRow key={value} title={label}><button type="button" className="settings-text" disabled={state.disabled}
      aria-label={t('settings.translation.removeKnown', { language: label })} onClick={() => put(known.filter(code => code !== value))}>{t('settings.translation.remove')}</button></SettingRow>)}</>;
}
function ExcludedSites() {
  const { t, state, row } = useEntry('translationExcludedSites');
  return <><SettingRow {...row} />{(state.preferences?.translationExcludedSites ?? []).map(origin => <SettingRow key={origin} title={origin}>
    <button type="button" className="settings-text" disabled={state.disabled} aria-label={t('settings.translation.removeSite', { site: origin })}
      onClick={() => state.change('translationExcludedSites', { method: 'settings.allowTranslationSite', origin }, preferences => ({ ...preferences,
        translationExcludedSites: preferences.translationExcludedSites?.filter(site => site !== origin) }))}>{t('settings.translation.remove')}</button></SettingRow>)}</>;
}
function Integration({ id }: { id: string }) {
  const { state, row, title } = useEntry(id);
  const provider = id.slice('integration.'.length) as Extract<SettingsCommand, { method: 'settings.setIntegration' }>['provider'];
  return <SettingRow {...row}><Switch label={title} checked={integrationEnabled(state.preferences?.integrations, provider)} disabled={state.disabled}
    onChange={enabled => state.change(id, { method: 'settings.setIntegration', provider, enabled }, preferences =>
      ({ ...preferences, integrations: { ...preferences.integrations, [provider]: enabled } }))} /></SettingRow>;
}
function NotesProvider() {
  const { t, state, row, title } = useEntry('notesProvider');
  const services = state.preferences?.integrations, docs = integrationEnabled(services, 'googleDocs'), word = integrationEnabled(services, 'word');
  const preferred = state.preferences?.notesProvider ?? 'googleDocs';
  const value = integrationEnabled(services, preferred) ? preferred : docs ? 'googleDocs' : word ? 'word' : '';
  return <SettingRow {...row} detail={value ? row.detail : t('settings.notes.disabled')}>
    <Segments<'googleDocs' | 'word' | ''> id="notes-provider" label={title} value={value} disabled={state.disabled}
      options={[{ value: 'googleDocs', label: 'Google Docs', disabled: !docs }, { value: 'word', label: 'Word', disabled: !word }]}
      onChange={next => { if (next) state.set('notesProvider', 'notesProvider', next); }} /></SettingRow>;
}
function SpaceShortcuts() {
  const { state, row, title } = useEntry('spaceShortcutsAlt');
  return <SettingRow {...row}><Segments<'ctrl' | 'alt'> id="space-shortcuts" label={title} value={state.preferences?.spaceShortcutsAlt ? 'alt' : 'ctrl'} disabled={state.disabled}
    options={[{ value: 'ctrl', label: 'Ctrl + 1…9' }, { value: 'alt', label: 'Alt + 1…9' }]}
    onChange={value => state.set('spaceShortcutsAlt', 'spaceShortcutsAlt', value === 'alt')} /></SettingRow>;
}
function Version() {
  const { t, state: { action, busy, data, picked, flash } } = useEntry('version');
  return <div className="setting-hero" data-setting="version" data-picked={picked === 'version' || undefined} data-flash={flash === 'version' || undefined}>
    <div className="setting-text"><div className="setting-name"><span>Sol {data?.version ?? '…'}</span></div>
      <div className="setting-detail">Chromium {data?.chromiumVersion ?? '…'}</div></div>
    <div className="setting-control"><button type="button" className="settings-secondary" data-action="release-notes" disabled={busy || !data?.ready}
      onClick={() => void action({ method: 'settings.whatsNew' })}>{t('settings.releases.open')}<ArrowUpRight size={14} /></button></div>
  </div>;
}
/** In search: a setting that is a form or a list on its page. */
function Elsewhere({ entry }: { entry: SettingEntry }) {
  const { t, state: { open }, row } = useEntry(entry.id);
  return <SettingRow {...row} reset={undefined}><button type="button" className="settings-secondary" onClick={() => open(entry.page, entry.id)}>{t('settings.search.open')}</button></SettingRow>;
}

const rows: Record<string, () => React.ReactNode> = {
  defaultBrowser: DefaultBrowser, clock: ClockFormat, startup: Startup, downloadDirectory: DownloadFolder, 
  autoArchiveHours: AutoArchive, unloadMinutes: UnloadTabs, sidebarAddressBar: AddressBar, backdrop: BackdropMaterial,
  backdropTint: BackdropTransparency, searchEngine: SearchEngine, siteSearchActivation: SiteSearchKey, interfaceLanguage: InterfaceLanguageRow,
  translationTarget: TranslationTarget, translationKnownLanguages: KnownLanguages, translationExcludedSites: ExcludedSites, notesProvider: NotesProvider,
  spaceShortcutsAlt: SpaceShortcuts, littleSolBinding: LittleSolShortcut, version: Version,
};
/** One setting of the catalogue, with its control: the same row on its page and in the search. */
export function Setting({ id }: { id: string }) {
  const entry = entries.get(id)!;
  const Row = rows[id];
  if (Row) return <Row />;
  if (id.startsWith('integration.')) return <Integration id={id} />;
  if (entry.elsewhere) return <Elsewhere entry={entry} />;
  return <PreferenceSwitch id={id} />;
}
