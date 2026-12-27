import { useEffect, useMemo, useRef, useState } from 'react';
import { Ellipsis, Image as ImageIcon, ListFilter, RotateCw } from 'lucide-react';
import type { DownloadItem, Snapshot } from '../../../packages/browser-contracts/src';
import { request } from './bridge';
import { Icon } from './Icon';
import { FileIcon } from './FileIcon';
import { LibrarySelect } from './LibrarySelect';
import { useDragOut } from './Downloads';
import { fileKind, formatBytes, fraction, hasPreview, isActive, statusLine, type FileKind } from './downloads-model';
import { downloadDate, downloadedWithin, matches, mergeLibraryFiles, parseDownloadsPage, parseScreenshotsPage, savedStatus,
  type DownloadedWhen, type LibraryFile, type SavedDownload, type Screenshot } from './downloads-page-model';
import { useMessages } from './i18n';
import { nativeQuery } from './native-query';

type FileAction = 'open' | 'show' | 'copy' | 'copyLink' | 'retry' | 'recycle' | 'remove' | 'drag';
/** A file-type chip: a kind by extension, or the Windows Screenshots folder. */
type Chip = Exclude<FileKind, 'other'> | 'screenshots';
const chips: Chip[] = ['image', 'video', 'audio', 'document', 'archive', 'app', 'screenshots'];
const periods: DownloadedWhen[] = ['today', 'week', 'month'];
const errorText = (e: unknown) => e instanceof Error ? e.message.replace(/^\d+: /, '') : String(e);
/** The first day of the week for the interface language (Monday when unknown). */
function firstDayOfWeek() {
  try {
    const locale = new Intl.Locale(document.documentElement.lang || 'en') as Intl.Locale & { getWeekInfo?: () => { firstDay: number }; weekInfo?: { firstDay: number } };
    return locale.getWeekInfo?.().firstDay ?? locale.weekInfo?.firstDay ?? 1;
  } catch { return 1; }
}

/** Library > Downloads: this session's transfers on top (live, from the
 * snapshot), then every saved download and the user's Windows screenshots,
 * newest first, one row each with the file's own picture. Click opens, a drag
 * hands the file itself to Windows, Retry fetches the link again, "…" has the
 * rest. Paths and links stay native; ids are resolved there (downloads_page.h,
 * screenshots.h). */
export function LibraryDownloads({ snapshot }: { snapshot: Snapshot }) {
  const t = useMessages();
  const [items, setItems] = useState<SavedDownload[]>();
  const [more, setMore] = useState(false);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState('');
  const [notice, setNotice] = useState('');
  const [search, setSearch] = useState('');
  const [selected, setSelected] = useState<Chip[]>([]);
  const [when, setWhen] = useState<DownloadedWhen>();
  const [filtering, setFiltering] = useState(false);
  const filterButton = useRef<HTMLButtonElement>(null);
  const wasFiltering = useRef(false);
  // Done (or Escape) puts the search row back and focus on its Filter button.
  useEffect(() => {
    if (wasFiltering.current && !filtering) filterButton.current?.focus({ preventScroll: true });
    wasFiltering.current = filtering;
  }, [filtering]);
  const [shots, setShots] = useState<{ items: Screenshot[]; more: boolean; folder: boolean; consent: 'ask' | 'show' | 'hide' }>();
  const generation = useRef(0);
  const shotGeneration = useRef(0);
  const session = snapshot.downloads ?? [];
  const active = session.filter(isActive);
  // A download of this session that finished (or left the list) changes the saved list.
  const settled = session.filter(item => !isActive(item)).map(item => `${item.id}:${item.state}`).join(',');

  async function load(before = 0) {
    const mine = ++generation.current;
    setLoading(true);
    try {
      const page = parseDownloadsPage(await nativeQuery({ method: 'downloads.page', before }));
      if (mine !== generation.current) return;
      setItems(previous => before ? [...(previous ?? []), ...page.items] : page.items);
      setMore(page.more); setError('');
    } catch { if (mine === generation.current) setError(t('library.downloadsFailed')); }
    finally { if (mine === generation.current) setLoading(false); }
  }
  useEffect(() => { void load(); }, [settled]);
  // Windows screenshots: read when the section opens and again when the window
  // comes back (Win+Print Screen and the Snipping Tool save without Sol).
  async function loadShots(before = 0) {
    const mine = ++shotGeneration.current;
    try {
      const page = parseScreenshotsPage(await nativeQuery({ method: 'screenshots.page', before }));
      if (mine !== shotGeneration.current) return;
      setShots(previous => ({ items: before ? [...(previous?.items ?? []), ...page.items] : page.items, more: page.more, folder: page.folder,
        consent: page.consent }));
    } catch { if (mine === shotGeneration.current) setShots(previous => previous ?? { items: [], more: false, folder: false, consent: 'hide' }); }
  }
  useEffect(() => {
    void loadShots();
    const refresh = () => { if (document.visibilityState === 'visible') void loadShots(); };
    window.addEventListener('focus', refresh);
    document.addEventListener('visibilitychange', refresh);
    return () => { window.removeEventListener('focus', refresh); document.removeEventListener('visibilitychange', refresh); };
  }, []);
  // The person's answer to the offer below; the filter changes it later.
  async function chooseShots(value: 'show' | 'hide') {
    try { await nativeQuery({ method: 'screenshots.consent', value }); setSelected(list => list.filter(chip => chip !== 'screenshots')); await loadShots(); }
    catch (e) { setError(errorText(e)); }
  }
  const shotsShown = shots?.consent === 'show';
  useEffect(() => { if (!notice) return; const timer = window.setTimeout(() => setNotice(''), 2400); return () => window.clearTimeout(timer); }, [notice]);

  async function act(item: LibraryFile, action: FileAction) {
    try {
      await nativeQuery({ method: item.source === 'w' ? 'screenshots.file' : 'downloads.file', id: item.id, action });
      if (action === 'copyLink') setNotice(t('library.linkCopied'));
      else if (action === 'copy') setNotice(t('library.fileCopied', { name: item.name }));
      else if (action === 'retry') setNotice(t('library.retrying', { name: item.name }));
      if (action !== 'remove' && action !== 'recycle') return;
      if (item.source === 'w') setShots(list => list && { ...list, items: list.items.filter(other => other.id !== item.id) });
      else setItems(list => list?.filter(other => other.id !== item.id));
    } catch (e) { setError(errorText(e)); }
  }
  const control = (item: DownloadItem, action: 'pause' | 'resume' | 'cancel') =>
    request({ method: 'downloads.control', id: item.id, action }).catch(() => undefined);

  // Which lists the chips ask for: Screenshots (and Images) include the
  // Windows folder; any other chip, or none, includes the downloads.
  const kinds: FileKind[] = selected.filter((chip): chip is Exclude<FileKind, 'other'> => chip !== 'screenshots');
  const wantShots = shotsShown && (!selected.length || selected.includes('screenshots') || selected.includes('image'));
  const wantDownloads = !selected.length || kinds.length > 0;
  const onlyShots = selected.length > 0 && !wantDownloads;
  const downloadsMore = wantDownloads && more, shotsMore = wantShots && !!shots?.more;
  const files = useMemo(() => mergeLibraryFiles(wantDownloads ? items ?? [] : [], downloadsMore, wantShots ? shots?.items ?? [] : [], shotsMore),
    [items, downloadsMore, shots, shotsMore, wantDownloads, wantShots]);
  const weekStart = useMemo(firstDayOfWeek, []);
  const now = Date.now();
  const kindFits = (name: string) => !kinds.length || kinds.includes(fileKind(name));
  const inPeriod = (time: number) => !when || downloadedWithin(when, time, now, weekStart);
  const shownActive = wantDownloads ? active.filter(item => matches(item, search) && kindFits(item.name)) : [];
  const shown = files.filter(item => matches(item, search) && inPeriod(item.finishedAt) &&
    (item.source === 'w' ? wantShots : kindFits(item.name)));
  async function loadMore() {
    // The list whose last loaded file sets the cut-off reads its next page.
    const lastDownload = items?.at(-1)?.finishedAt ?? 0, lastShot = shots?.items.at(-1)?.finishedAt ?? 0;
    const pending: Promise<void>[] = [];
    if (downloadsMore && (!shotsMore || lastDownload >= lastShot)) pending.push(load(lastDownload));
    if (shotsMore && (!downloadsMore || lastShot >= lastDownload)) pending.push(loadShots(lastShot));
    await Promise.all(pending);
  }
  const filters = selected.length + (when ? 1 : 0);
  const filtered = !!search.trim() || filters > 0;
  const toggle = (chip: Chip) => setSelected(list => list.includes(chip) ? list.filter(other => other !== chip) : [...list, chip]);
  const locale = document.documentElement.lang || undefined;

  return <section className="library-downloads" aria-label={t('settings.section.downloads')}>
    {/* Filter takes the search row's place and pushes the list down; Done brings the search back. */}
    {filtering ? <FilterPanel selected={selected} when={when} toggle={toggle} setWhen={setWhen} screenshots={shots?.consent} choose={value => void chooseShots(value)}
      reset={() => { setSelected([]); setWhen(undefined); }} close={() => setFiltering(false)} /> :
      <div className="library-filters library-toolbar">
        <label className="library-search"><Icon name="search" /><input type="search" aria-label={t('downloads.search')}
          placeholder={t('downloads.search')} value={search} maxLength={200} spellCheck={false} onChange={event => setSearch(event.target.value)} /></label>
        <button ref={filterButton} type="button" className="library-action library-filter-button" aria-expanded={false} aria-controls="library-download-filters"
          data-active={filters > 0} onClick={() => setFiltering(true)}>
          <ListFilter size={15} strokeWidth={1.9} aria-hidden="true" />{t('library.filter')}
          {filters > 0 && <span className="library-filter-count">{filters}</span>}</button>
      </div>}
    {error && <p className="library-notice" role="alert">{error}</p>}
    <div className="library-scroll" aria-busy={loading}>
      {shots?.consent === 'ask' && !filtering && <section className="library-shots-offer" aria-labelledby="library-shots-offer-title">
        <ImageIcon size={20} strokeWidth={1.7} aria-hidden="true" />
        <div><h2 id="library-shots-offer-title">{t('library.screenshotsOffer')}</h2><p>{t('library.screenshotsOfferDetail')}</p></div>
        <div className="library-shots-offer-actions">
          <button type="button" className="library-action" onClick={() => void chooseShots('hide')}>{t('library.screenshotsOfferNo')}</button>
          <button type="button" className="library-action library-primary" onClick={() => void chooseShots('show')}>{t('library.screenshotsOfferYes')}</button>
        </div></section>}
      {shownActive.length > 0 && <section className="library-download-group" aria-label={t('downloads.progress')}>
        <h2 className="library-download-day">{t('downloads.progress')}<span>{shownActive.length}</span></h2>
        <ul className="library-list library-download-active">{shownActive.map(item => <ActiveRow key={item.id} item={item} control={control} />)}</ul>
      </section>}
      {(onlyShots ? !shots : !items && !error) ? <div className="library-download-skeleton" aria-hidden="true">{Array.from({ length: 7 }, (_, i) => <span key={i} />)}</div> :
        !shown.length && !shownActive.length ? (onlyShots && !search.trim() && !when
          ? <div className="library-empty"><ImageIcon size={22} strokeWidth={1.6} aria-hidden="true" /><p>{t('library.noScreenshots')}</p>
            <small>{t(shots?.folder === false ? 'library.screenshotsNoFolder' : 'library.screenshotsHint')}</small></div>
          : <div className="library-empty"><Icon name={filtered ? 'search' : 'download'} />
            <p>{t(filtered ? 'downloads.noResults' : 'downloads.none')}</p>
            {!filtered && <small>{t('library.downloadsHint')}</small>}</div>) :
        <ul className="library-list library-download-list">{shown.map(item =>
          <DownloadRow key={item.source + item.id} item={item} act={act} date={downloadDate(item.finishedAt, now, locale)} />)}</ul>}
      {(downloadsMore || shotsMore) && <button className="library-action library-download-more" type="button" disabled={loading}
        onClick={() => void loadMore()}>{t('library.more')}</button>}
    </div>
    {notice && <p className="library-download-toast" role="status">{notice}</p>}
  </section>;
}

/** "Filter downloads", in place of the search row: file-type chips (any of them) and one period. */
function FilterPanel({ selected, when, toggle, setWhen, reset, close, screenshots, choose }: { selected: Chip[]; when?: DownloadedWhen;
  toggle: (chip: Chip) => void; setWhen: (when?: DownloadedWhen) => void; reset: () => void; close: () => void; screenshots?: 'ask' | 'show' | 'hide'; choose: (value: 'show' | 'hide') => void }) {
  const t = useMessages();
  const panel = useRef<HTMLDivElement>(null);
  // The panel takes focus (Escape closes it; Tab reaches the chips) without ringing a chip.
  useEffect(() => { panel.current?.focus({ preventScroll: true }); }, []);
  return <div ref={panel} tabIndex={-1} id="library-download-filters" className="library-filter-panel" role="group" aria-label={t('library.filterTitle')}
    onKeyDown={event => { if (event.key === 'Escape') { event.preventDefault(); event.stopPropagation(); close(); } }}>
    <header><strong>{t('library.filterTitle')}</strong>
      {(selected.length > 0 || when) && <button type="button" className="library-filter-reset" onClick={reset}>{t('library.filterReset')}</button>}
      <button type="button" className="library-action library-filter-done" onClick={close}>{t('library.filterDone')}</button></header>
    <h3>{t('library.filterKind')}</h3>
    <div className="library-chips">{chips.filter(chip => screenshots === 'show' || chip !== 'screenshots').map(chip => <button key={chip} type="button" className="library-chip" aria-pressed={selected.includes(chip)}
      onClick={() => toggle(chip)}>{t(`library.kind.${chip}`)}</button>)}</div>
    <h3>{t('library.filterWhen')}</h3>
    <div className="library-chips">{periods.map(period => <button key={period} type="button" className="library-chip" aria-pressed={when === period}
      onClick={() => setWhen(when === period ? undefined : period)}>{t(`library.when.${period}`)}</button>)}</div>
    {(screenshots === 'show' || screenshots === 'hide') && <label className="library-filter-shots"><span>{t('library.screenshotsShow')}</span>
      <input type="checkbox" role="switch" checked={screenshots === 'show'} onChange={event => choose(event.target.checked ? 'show' : 'hide')} /></label>}
  </div>;
}

function ActiveRow({ item, control }: { item: DownloadItem; control: (item: DownloadItem, action: 'pause' | 'resume' | 'cancel') => void }) {
  const t = useMessages();
  const progress = fraction(item);
  return <li className="library-download-row" data-state={item.state}>
    <FileIcon source="s" id={item.id} name={item.name} size={32} ready={false} />
    <span className="library-row-text"><strong>{item.name}</strong>
      <small>{[item.origin, statusLine(item, t)].filter(Boolean).join(' · ')}</small>
      <span className="library-download-progress" data-paused={item.state === 'paused'} data-indeterminate={progress === undefined}>
        <span style={{ width: `${Math.round((progress ?? .35) * 100)}%` }} /></span></span>
    {item.state === 'in_progress'
      ? <button type="button" className="library-icon-button" aria-label={t('downloads.pauseNamed', { name: item.name })} data-tip={t('downloads.pause')} onClick={() => control(item, 'pause')}><Icon name="pause" /></button>
      : <button type="button" className="library-icon-button" aria-label={t('downloads.resumeNamed', { name: item.name })} data-tip={t('downloads.resume')} onClick={() => control(item, 'resume')}><Icon name="play" /></button>}
    <button type="button" className="library-icon-button" aria-label={t('downloads.cancelNamed', { name: item.name })} data-tip={t('common.cancel')} onClick={() => control(item, 'cancel')}><Icon name="close" /></button>
  </li>;
}

function DownloadRow({ item, act, date }: { item: LibraryFile; act: (item: LibraryFile, action: FileAction) => void; date: string }) {
  const t = useMessages();
  const openable = item.state === 'complete' && item.exists;
  const shot = item.source === 'w';
  const drag = useDragOut(openable, () => act(item, 'drag'));
  // A finished file that is no longer there, unlike a canceled or failed
  // download, which never had one (it keeps its type's icon, dimmed).
  const missing = item.state === 'complete' && !item.exists;
  const status = missing ? t('library.fileMissing') : savedStatus(item, t);
  // Status first, then where and when it came from, so repeated attempts at one file differ.
  const meta = [status || (item.total > 0 ? formatBytes(item.total) : ''), shot ? t('library.screenshot') : item.origin || t('downloads.device'), date]
    .filter(Boolean).join(' — ');
  const retry = !shot && !!item.link;
  const actions = [
    { value: 'open', label: t('library.openNamed', { name: item.name }), disabled: !openable },
    { value: 'show', label: t('library.showInFolder'), disabled: !openable },
    { value: 'copy', label: t('library.copyNamed', { name: item.name }), disabled: !openable, group: ' ' },
    ...(shot ? [] : [{ value: 'copyLink', label: t('library.copyLink'), disabled: !item.link, group: ' ' }]),
    ...(shot ? [] : [{ value: 'remove', label: t('library.removeFromList'), group: '  ' }]),
    { value: 'recycle', label: t('downloads.recycle'), disabled: !openable, group: '  ' },
  ];
  return <li className="library-download" data-state={item.state} data-missing={missing} data-source={item.source}>
    <button type="button" className="library-download-open" disabled={!openable} data-library-download={`${item.source}${item.id}`}
      aria-label={openable ? t('downloads.open', { name: item.name }) : `${item.name}, ${meta}`} {...drag.handlers}
      onClick={() => { if (!drag.consumeClick()) act(item, 'open'); }}>
      <FileIcon source={item.source} id={item.id} name={item.name} size={32} ready={openable} cover={openable && hasPreview(item.name)} />
      <span className="library-row-text"><strong>{item.name}</strong><small>{meta}</small></span>
    </button>
    <span className="library-download-actions">
      {retry && <button type="button" className="library-icon-button" data-action="retry-download" aria-label={t('library.retryNamed', { name: item.name })}
        data-tip={t('library.retry')} onClick={() => act(item, 'retry')}><RotateCw size={15} strokeWidth={1.9} aria-hidden="true" /></button>}
      <LibrarySelect className="library-icon-button library-download-menu" label={t('downloads.moreNamed', { name: item.name })} value="" align="end" width={264}
        trigger={<Ellipsis size={16} strokeWidth={2} aria-hidden="true" />} choices={actions}
        onChange={value => act(item, value as FileAction)} />
    </span>
  </li>;
}
