import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { createInterfaceIntl, message, useMessages, type MessageId } from './i18n';
import { parseSettingsSnapshot, type SettingsCommand, type SettingsSnapshot } from '../../../packages/browser-contracts/src';
import { applyTheme } from './theme-apply';
import { BlockerSettings } from './BlockerSettings';
import { ImportSettings } from './ImportSettings';
import { KeyboardSettings, ShortcutRow } from './KeyboardSettings';
import { ProfilesSettings } from './ProfilesSettings';
import { ProtectedMediaSettings } from './ProtectedMediaSettings';
import { SettingGroup } from './SettingControls';
import { SettingsNav } from './SettingsNav';
import { resettable, Setting, settingAvailable } from './SettingsRows';
import { SiteSearchSettings } from './SiteSearchSettings';
import { SyncSettings } from './SyncSettings';
import { SettingsChanges } from './settings-changes';
import { pageTitles, sectionOf, settingsCatalog, settingsSections, type PageId, type SectionId, type SettingEntry } from './settings-catalog';
import { SettingsContext, type SettingsState } from './settings-context';
import { searchSettings, type SearchItem } from './settings-search';
import './settings.css';

class SettingsFailure extends Error {
  readonly code: number;
  constructor(code: number, reason: string) { super(reason); this.code = code; }
}
function query(command: object): Promise<SettingsSnapshot> {
  return new Promise((resolve, reject) => {
    if (!window.cefQuery) { reject(new Error('Native bridge unavailable')); return; }
    let id = -1;
    // A native folder chooser waits for the person, not a five-second RPC; so do the
    // leave-page dialogs of tabs that close before a profile change.
    const interactive = 'method' in command && (command.method === 'settings.chooseDownloadFolder' || command.method === 'profile.create' ||
      command.method === 'profile.delete');
    const timeout = interactive ? undefined : setTimeout(() => { if (id >= 0) window.cefQueryCancel?.(id); reject(new Error('Settings request timed out')); }, 5000);
    try {
      id = window.cefQuery({ request: JSON.stringify(command), persistent: false,
        onSuccess: raw => { clearTimeout(timeout); try { resolve(parseSettingsSnapshot(raw)); } catch (error) { reject(error); } },
        onFailure: (code, reason) => { clearTimeout(timeout); reject(new SettingsFailure(code, reason)); } });
    } catch (error) { clearTimeout(timeout); reject(error); }
  });
}
const reasonOf = (error: unknown) => error instanceof Error ? error.message : String(error);

// The search reads every text in both languages, whichever one Sol is shown in.
const languages = [createInterfaceIntl('en'), createInterfaceIntl('uk')];
const inBoth = (id: MessageId) => languages.map(intl => String(intl.messages[id] ?? message(intl, id))).join(' ');
function searchItem(entry: SettingEntry): SearchItem {
  const section = sectionOf(entry.page);
  return { id: entry.id, fields: [
    { text: typeof entry.title === 'string' ? inBoth(entry.title) : entry.title.name, weight: 10 },
    { text: entry.words, weight: 7 },
    { text: [section.title, pageTitles[entry.page], ...entry.group ? [entry.group] : []].map(inBoth).join(' '), weight: 4 },
    { text: entry.detail ? inBoth(entry.detail) : '', weight: 3 },
  ] };
}
const catalogItems = settingsCatalog.map(searchItem);
const MAX_RESULTS = 20;
type Found = { id: string; page: PageId };

/** Pages native code can open Settings on. */
const requested: Record<string, PageId> = { import: 'import', search: 'search', siteSearch: 'siteSearch', languages: 'languages',
  protectedMedia: 'protectedMedia', profiles: 'profiles', newProfile: 'profiles' };

export function Settings() {
  const t = useMessages();
  const [page, setPage] = useState<PageId>('general');
  const [expanded, setExpanded] = useState<SectionId | undefined>('general');
  const [term, setTerm] = useState(''), [picked, setPicked] = useState(0);
  const [target, setTarget] = useState<{ id: string }>();
  const [flash, setFlash] = useState<string>();
  const content = useRef<HTMLElement>(null), field = useRef<HTMLInputElement>(null);
  const [data, setData] = useState<SettingsSnapshot>();
  const [error, setError] = useState(''), [errors, setErrors] = useState<Record<string, string>>({});
  const [profileCreateRequest, setProfileCreateRequest] = useState(0);
  const [running, setRunning] = useState(0);
  const [, redraw] = useState(0);
  const readySent = useRef(false), alive = useRef(true), sequence = useRef(0);
  const translate = useRef(t);
  useEffect(() => { translate.current = t; }, [t]);

  const accept = useCallback((next: SettingsSnapshot) => { ++sequence.current; if (alive.current) setData(next); }, []);
  const [changes] = useState(() => new SettingsChanges(query, {
    changed: () => redraw(value => value + 1),
    saved: next => accept(next),
    failed: (id, failure) => {
      if (!alive.current) return;
      // Native code explains a refused shortcut (which command has it) in the person's language.
      const explained = failure instanceof SettingsFailure && failure.code === 409 && (id.startsWith('shortcut.') || id === 'littleSolBinding' || id === 'spaceShortcutsAlt');
      setErrors(current => ({ ...current, [id]: explained ? failure.message : translate.current('settings.saveFailed') }));
    },
  }));
  const refresh = useCallback(async () => {
    const request = ++sequence.current;
    try {
      const next = await query({ method: 'settings.get' } satisfies SettingsCommand);
      if (alive.current && request === sequence.current) { setData(next); setError(''); }
    } catch (failure) { if (alive.current && request === sequence.current) setError(reasonOf(failure)); }
  }, []);

  const open = useCallback((next: PageId, setting?: string) => {
    setPage(next); setExpanded(sectionOf(next).pages.length > 1 ? sectionOf(next).id : undefined);
    setTerm(''); setError(''); setFlash(undefined); setTarget(setting ? { id: setting } : undefined);
  }, []);
  useEffect(() => {
    const show = (event: Event) => {
      const name = String((event as CustomEvent).detail);
      if (!Object.hasOwn(requested, name)) return;
      open(requested[name]);
      if (name === 'newProfile') setProfileCreateRequest(value => value + 1);
    };
    window.addEventListener('red-settings-section', show);
    return () => window.removeEventListener('red-settings-section', show);
  }, [open]);
  useLayoutEffect(() => { if (!target) content.current?.scrollTo(0, 0); }, [page, term, target]);
  // Jump to a setting: its row may come a moment later (the ad blocker answers first).
  useEffect(() => {
    if (!target) return;
    let tries = 0;
    const find = () => {
      const row = content.current?.querySelector<HTMLElement>(`[data-setting="${CSS.escape(target.id)}"]`);
      if (!row) { if (++tries < 40) timer = window.setTimeout(find, 50); return; }
      row.scrollIntoView({ block: 'center' });
      row.querySelector<HTMLElement>('input:checked, input:not([type=radio]), select, .setting-control button, button, textarea')?.focus({ preventScroll: true });
      setFlash(target.id);
      timer = window.setTimeout(() => setFlash(undefined), 1600);
    };
    let timer = window.setTimeout(find);
    return () => window.clearTimeout(timer);
  }, [target]);
  useEffect(() => {
    alive.current = true; void refresh();
    const focus = () => void refresh();
    // Typing anywhere starts a search, unless a field, a list or a shortcut being recorded wants the key.
    const type = (event: KeyboardEvent) => {
      if (event.defaultPrevented || !field.current || document.querySelector('dialog[open]')) return;
      if (event.ctrlKey && !event.altKey && !event.shiftKey && event.code === 'KeyF') { event.preventDefault(); field.current.focus(); field.current.select(); return; }
      if (event.key.length !== 1 || event.key === ' ' || event.ctrlKey || event.altKey || event.metaKey || event.isComposing) return;
      const element = event.target instanceof Element ? event.target : undefined;
      if (element?.closest('input:not([type=range],[type=radio],[type=checkbox]), select, textarea, summary, [data-recording]')) return;
      field.current.focus();
    };
    // The theme editor sends a change for every step of a drag.
    let theme = 0;
    const recolor = () => { window.clearTimeout(theme); theme = window.setTimeout(focus, 80); };
    window.addEventListener('focus', focus); window.addEventListener('keydown', type); window.addEventListener('red-settings-theme', recolor);
    return () => { alive.current = false; window.clearTimeout(theme);
      window.removeEventListener('focus', focus); window.removeEventListener('keydown', type); window.removeEventListener('red-settings-theme', recolor); };
  }, [refresh]);
  useLayoutEffect(() => {
    // The window comes up with its data, or with the error that kept the data away (never stays hidden).
    if (!data && !error) return;
    if (data) applyTheme(data.theme);
    if (!readySent.current) {
      readySent.current = true;
      void query({ method: 'settings.ready' } satisfies SettingsCommand).catch(failure => setError(reasonOf(failure)));
    }
  }, [data, error]);

  const change = useCallback<SettingsState['change']>((id, command, apply) => {
    setErrors(current => { if (!(id in current)) return current; const next = { ...current }; delete next[id]; return next; });
    changes.set({ id, command, apply });
  }, [changes]);
  const set = useCallback<SettingsState['set']>((id, key, value) =>
    change(id, { method: 'settings.set', key, value } as SettingsCommand, preferences => ({ ...preferences, [key]: value })), [change]);
  const action = useCallback(async (command: SettingsCommand) => {
    setRunning(count => count + 1); setError('');
    try { await changes.run(command); }
    catch (failure) { if (alive.current) setError(reasonOf(failure)); }
    finally { if (alive.current) setRunning(count => count - 1); }
  }, [changes]);
  const runProfile = useCallback((command: SettingsCommand) => changes.run(command), [changes]);

  const preferences = data ? changes.overlay(data.preferences) : undefined;
  const busy = running > 0, ready = !!data?.ready, disabled = !ready || !!data?.preferencesError;
  // A private or standalone window has no profiles, sync or import.
  const sections = useMemo(() => data?.standalone ? settingsSections.filter(section => section.id !== 'profiles') : settingsSections, [data?.standalone]);
  const searching = !!term.trim();
  const state: SettingsState = { data, preferences, disabled, busy, set, change, action, refresh: () => void refresh(), setError, errors, open, term, flash };

  const items = useMemo<SearchItem[]>(() => [...catalogItems, ...(data?.keyboard ?? []).map(shortcut => ({ id: `shortcut.${shortcut.action}`, fields: [
    { text: shortcut.title, weight: 10 }, { text: `${shortcut.action.replace(/([A-Z])/gu, ' $1')} ${shortcut.label}`, weight: 7 },
    { text: 'shortcut key keyboard скорочення клавіша клавіатура', weight: 4 }] }))], [data?.keyboard]);
  let results: Found[] = [];
  if (searching) {
    const pages = new Set(sections.flatMap(section => section.pages));
    const found = searchSettings(items, term).map((id): Found => ({ id, page: settingsCatalog.find(entry => entry.id === id)?.page ?? 'keyboard' }))
      .filter(({ id, page: place }) => pages.has(place) && settingAvailable(id, state)).slice(0, MAX_RESULTS);
    // Together by page, the page with the best result first.
    results = [...new Set(found.map(item => item.page))].flatMap(place => found.filter(item => item.page === place));
  }
  state.picked = results[Math.min(picked, results.length - 1)]?.id;

  function type(next: string) { setTerm(next); setPicked(0); setTarget(undefined); setFlash(undefined); }
  function move(step: 1 | -1) {
    const next = Math.max(0, Math.min(results.length - 1, picked + step));
    setPicked(next);
    content.current?.querySelector(`[data-setting="${CSS.escape(results[next]?.id ?? '')}"]`)?.scrollIntoView({ block: 'nearest' });
  }
  function pageName(place: PageId) {
    const section = sectionOf(place);
    return section.pages.length > 1 ? `${t(section.title)} › ${t(pageTitles[place])}` : t(pageTitles[place]);
  }

  /** The page's plain rows, in the groups of the catalogue. */
  function groups(place: PageId) {
    const list: { title?: MessageId; ids: string[] }[] = [];
    for (const entry of settingsCatalog) {
      if (entry.page !== place || entry.elsewhere || !settingAvailable(entry.id, state)) continue;
      if (list.length && list.at(-1)!.title === entry.group) list.at(-1)!.ids.push(entry.id);
      else list.push({ title: entry.group, ids: [entry.id] });
    }
    return list.map(({ title, ids }) => <SettingGroup key={ids[0]} title={title && t(title)}
      id={title === 'settings.integration.services' ? 'integration-services' : undefined}>
      {ids.map(id => <Setting key={id} id={id} />)}</SettingGroup>);
  }
  function contents() {
    switch (page) {
      case 'siteSearch': return <SiteSearchSettings sites={data?.preferences.siteSearches} disabled={disabled || busy} save={action} onError={setError} nativeError={error} />;
      case 'blocker': return <BlockerSettings />;
      case 'profiles': return <ProfilesSettings profiles={data?.profiles ?? []} spaces={data?.spaces ?? []} activeProfile={data?.activeProfile}
        createRequest={profileCreateRequest} suggestedSpace={data?.spaceId} onCreateRequestHandled={() => setProfileCreateRequest(0)} command={runProfile} />;
      case 'sync': return <SyncSettings ready={ready} />;
      case 'import': return <ImportSettings disabled={busy || !ready} profileName={data?.profiles?.find(profile => profile.id === 'default')?.name ?? 'Default'} />;
      case 'protectedMedia': return <ProtectedMediaSettings ready={ready} />;
      case 'keyboard': return <KeyboardSettings />;
      default: return groups(page);
    }
  }
  const resets = resettable(state, page);

  return <SettingsContext.Provider value={state}><div className="settings-shell">
    <SettingsNav sections={sections} page={page} expanded={expanded} term={term} field={field} onTerm={type} onMove={move}
      onEnter={() => { const result = results.find(item => item.id === state.picked); if (result) open(result.page, result.id); }}
      onOpen={open} onExpand={setExpanded} />
    <main className="settings-content" ref={content}>
      <div className="settings-page" key={searching ? 'search' : page} data-page={searching ? undefined : page}>
        <header className="settings-heading"><h1>{t(searching ? 'settings.search.results' : pageTitles[page])}</h1>
          {!searching && page === 'protectedMedia' && <span className="settings-beta" data-protected-media="experimental">{t('settings.protected.experimental')}</span>}
          {!searching && resets.length > 0 && <button type="button" className="settings-text" data-action="reset-page"
            onClick={() => { for (const reset of resets) reset?.(); }}>{t('settings.reset.page')}</button>}</header>
        {error && <p className="settings-error" role="alert">{error}</p>}
        {data?.preferencesError && <p className="settings-error" role="alert">{data.preferencesError}</p>}
        {!searching && contents()}
        {searching && [...new Set(results.map(item => item.page))].map(place => <SettingGroup key={place} title={pageName(place)}>
          {results.filter(item => item.page === place).map(({ id }) => {
            const shortcut = data?.keyboard.find(item => id === `shortcut.${item.action}`);
            return shortcut ? <ShortcutRow key={id} shortcut={shortcut} /> : <Setting key={id} id={id} />;
          })}</SettingGroup>)}
        {searching && !results.length && <div className="settings-nothing"><strong>{t('settings.search.nothing')}</strong>{t('settings.search.nothingDetail')}</div>}
        {searching && <p className="sr-only" role="status">{t('settings.search.count', { count: results.length })}</p>}
      </div>
    </main>
  </div></SettingsContext.Provider>;
}
