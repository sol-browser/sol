import { useMessages } from './i18n';
import { useEffect, useRef, useState } from 'react';
import { Check } from 'lucide-react';
import { focusOnMount } from './focus-on-mount';
import { WelcomeCard } from './WelcomeCard';
import type { Brought } from './welcome-model';
import {
  DATA_TYPES, defaultTypes, importTypeText, noteText, parsePreview, passwordExportPlace, parseReport, parseSources, previewLines, reportLines,
  type DataType, type ImportPreview, type ImportReport, type ImportSource, type ImportSourceId,
} from './import-model';

// The welcome's first step: pick the browser you used before, tick what to
// bring, and Sol imports it. The same native "import.*" commands as Settings >
// Import; this is the first-run version of that form, as one setup card.
// After an import: passwords that browser would not give up, then its extensions.
type Stage = 'browsers' | 'choose' | 'password' | 'working' | 'done' | 'locked' | 'extensions';
type Query = (command: Record<string, unknown>) => Promise<string>;
const ORDER: ImportSourceId[] = ['chrome', 'edge', 'arc', 'zen'];
const NAMES: Record<ImportSourceId, string> = { chrome: 'Chrome', edge: 'Edge', arc: 'Arc', zen: 'Zen' };

function BrowserIcon({ id, icons }: { id: ImportSourceId; icons: Record<string, string> }) {
  const src = icons[id];
  return src && src.startsWith('data:image/png;base64,') ? <img className="welcome-browser-icon" src={src} alt="" draggable={false} /> :
    <span className="welcome-browser-icon welcome-browser-letter" aria-hidden="true">{NAMES[id][0]}</span>;
}

type Props = {
  query: Query; ready: boolean; index: number; total: number; onDone: () => void;
  /** Spaces came over: what the rest of the setup need not ask. */
  onImported: (brought: Brought) => void;
};
export function WelcomeImport({ query, ready, index, total, onDone, onImported }: Props) {
  const t = useMessages();
  const [sources, setSources] = useState<ImportSource[] | null>(null);
  const [icons, setIcons] = useState<Record<string, string>>({});
  const [stage, setStage] = useState<Stage>('browsers');
  const [source, setSource] = useState<ImportSourceId | null>(null);
  const [profile, setProfile] = useState('');
  const [types, setTypes] = useState(defaultTypes('chrome'));
  const [primary, setPrimary] = useState('');
  const [preview, setPreview] = useState<ImportPreview>();
  const [report, setReport] = useState<ImportReport>();
  const [chosen, setChosen] = useState<string[]>([]);  // extensions
  const [saved, setSaved] = useState<number | null>(null);  // passwords, from an exported file
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const alive = useRef(true);

  useEffect(() => {
    alive.current = true;
    void query({ method: 'import.sources' }).then(raw => { if (alive.current) setSources(parseSources(raw)); }).catch(e => { setSources([]); setError(String(e)); });
    void query({ method: 'welcome.browserIcons' }).then(raw => {
      const value = JSON.parse(raw);
      if (alive.current && value && typeof value.icons === 'object') setIcons(value.icons);
    }).catch(() => undefined);
    return () => { alive.current = false; void query({ method: 'import.cancel' }).catch(() => undefined); };
  }, [query]);
  // Sol may still be starting when the step opens; the sources come once it is ready.
  useEffect(() => {
    if (!ready || (sources && sources.length)) return;
    void query({ method: 'import.sources' }).then(raw => { if (alive.current) { setSources(parseSources(raw)); setError(''); } }).catch(() => undefined);
  }, [ready]);  // eslint-disable-line react-hooks/exhaustive-deps

  const found = (id: ImportSourceId) => sources?.find(s => s.id === id);
  const current = source ? found(source) : undefined;
  const name = source ? NAMES[source] : '';
  // Browsers on this PC first, otherwise in a fixed order.
  const listed = [...ORDER].sort((a, b) => Number(!found(a)?.profiles.length) - Number(!found(b)?.profiles.length));
  const pick = (id: ImportSourceId) => {
    const item = found(id);
    if (!item?.profiles.length) return;
    if (id !== source) { setProfile(item.profiles[0].id); setTypes(defaultTypes(id)); setPrimary(''); }
    setSource(id); setError('');
  };
  // Read what the browser has, then import it straight away: the ticks were the choice.
  const start = async (password = primary) => {
    if (!source) return;
    setError(''); setStage('working'); setPreview(undefined);
    try {
      const read = parsePreview(await query({ method: 'import.read', profile, types, firstRun: true, ...(password ? { primaryPassword: password } : {}) }));
      if (!alive.current) return;
      if (!read) { setStage('choose'); return; }
      setPreview(read);
      if (read.needsPrimaryPassword || read.wrongPrimaryPassword) {
        setError(read.wrongPrimaryPassword ? t('welcome.import.wrongPassword') : '');
        setStage('password'); return;
      }
      setChosen(read.extensions.map(item => item.id)); setSaved(null);
      // Only locked passwords or extensions: nothing to write, straight to their cards.
      if (!previewLines(read, t).length && (read.passwords.appBound || read.extensions.length)) {
        setReport(undefined); setStage(read.passwords.appBound ? 'locked' : 'extensions'); return;
      }
      if (!previewLines(read, t).length) { setError(t('welcome.import.emptyProfile', { name })); setStage('choose'); return; }
      const done = parseReport(await query({ method: 'import.commit' }));
      if (!alive.current) return;
      setReport(done); setStage('done');
      if (done.spaces) onImported({ theme: source === 'arc' || source === 'zen', favorites: done.favorites > 0 || source === 'zen' });
    } catch (e) {
      if (!alive.current) return;
      setError(e instanceof Error ? e.message : String(e)); setStage('choose');
    }
  };
  const anyType = Object.values(types).some(Boolean);
  const later = { label: t('welcome.later'), run: onDone };
  const errorLine = error && <p className="welcome-note welcome-note-error" role="alert">{error}</p>;

  if (stage === 'browsers') return <WelcomeCard index={index} total={total} title={t('welcome.importTitle')} detail={t('welcome.importDetail')}
    next={() => { setError(''); setStage('choose'); }} nextDisabled={!ready || !source} later={later}>
    <div className="welcome-options welcome-browsers" role="radiogroup" aria-label={t('welcome.import.browsers')}>
      {listed.map(id => {
        const count = found(id)?.profiles.length ?? 0;
        const status = !sources ? t('welcome.import.looking') : count ? (count === 1 ? t('welcome.import.onPc') : t('welcome.import.profiles', { count })) : t('welcome.import.notOnPc');
        return <button key={id} type="button" role="radio" aria-checked={source === id} className="welcome-option welcome-browser" data-browser={id}
          data-aside="true" disabled={!ready || !count} onClick={() => pick(id)}>
          <span className="welcome-radio" aria-hidden="true" />
          <span className="welcome-option-text"><strong>{NAMES[id]}</strong><small>{status}</small></span>
          <span className="welcome-option-aside" aria-hidden="true"><BrowserIcon id={id} icons={icons} /></span>
        </button>;
      })}
    </div>
    {!ready && <p className="welcome-note">{t('welcome.starting')}</p>}
    {errorLine}
  </WelcomeCard>;

  if (stage === 'choose' || stage === 'password') return <WelcomeCard index={index} total={total} title={t('welcome.import.from', { name })}
    detail={stage === 'password' ? t('welcome.import.primary', { name }) : t('welcome.import.bring')}
    back={() => { setError(''); setStage('browsers'); }} nextLabel={t('welcome.import.import')}
    nextDisabled={!anyType || (stage === 'password' && !primary)} next={() => void start()} later={later}>
    {current && current.profiles.length > 1 && <div className="welcome-profiles" role="radiogroup" aria-label={t('welcome.import.profile', { name })}>
      {current.profiles.map(p => <button key={p.id} type="button" role="radio" aria-checked={profile === p.id} onClick={() => setProfile(p.id)}>{p.name}</button>)}
    </div>}
    {stage === 'choose' && source ? <div className="welcome-types" role="group" aria-label={t('welcome.import.bring')}>
      {DATA_TYPES[source].map(({ type }) => {
        const item = importTypeText(source, type, t, name);
        const on = types[type as DataType];
        return <label key={type} className="welcome-type" data-on={on}>
          <input type="checkbox" checked={on} onChange={e => setTypes({ ...types, [type]: e.currentTarget.checked })} />
          <span className="welcome-check" aria-hidden="true">{on && <Check size={13} strokeWidth={3} />}</span>
          <span className="welcome-type-text"><strong>{item.label}</strong>{item.hint && <small>{item.hint}</small>}</span>
        </label>;
      })}
      {source !== 'zen' && <p className="welcome-note">{source === 'arc' && `${t('welcome.import.arc')} `}{t('welcome.import.signIns')}</p>}
    </div> : <label className="welcome-password">
      <input type="password" value={primary} ref={focusOnMount} aria-label={t('welcome.import.primary', { name })}
        onChange={e => setPrimary(e.currentTarget.value)} onKeyDown={e => { if (e.key === 'Enter' && primary) void start(); }} />
    </label>}
    {errorLine}
  </WelcomeCard>;

  if (stage === 'working') return <WelcomeCard index={index} total={total} title={t('welcome.import.from', { name })}
    detail={preview ? t('welcome.import.working', { items: previewLines(preview, t).join(', ') }) : t('welcome.import.reading', { name })}
    next={() => undefined} busy>
    <div className="welcome-working" role="status">
      {source && <BrowserIcon id={source} icons={icons} />}
      <span className="welcome-spinner" aria-hidden="true" />
    </div>
  </WelcomeCard>;

  const locked = preview?.passwords.appBound ?? 0;
  const extensions = preview?.extensions ?? [];
  const afterPasswords = () => { setError(''); if (extensions.length) setStage('extensions'); else onDone(); };
  if (stage === 'locked') {
    // The browser alone can read these: it exports them to a file, Sol takes them from there.
    const choose = async () => {
      setError(''); setBusy(true);
      try {
        const file = parsePreview(await query({ method: 'import.chooseFile', kind: 'passwords', source }));
        if (!alive.current || !file) return;
        if (!file.passwords.ready) { setError(t('welcome.passwords.empty')); return; }
        const done = parseReport(await query({ method: 'import.commit' }));
        if (!alive.current) return;
        setSaved(done.passwords.added + done.passwords.existing);
        setError(done.errors.join(' '));
      } catch (e) { if (alive.current) setError(e instanceof Error ? e.message : String(e)); }
      finally { if (alive.current) setBusy(false); }
    };
    return <WelcomeCard index={index} total={total} title={t('welcome.passwords.title', { name })} detail={t('welcome.passwords.detail', { name, count: locked })}
      busy={busy} back={() => { setError(''); setStage(report ? 'done' : 'choose'); }} next={saved === null ? () => void choose() : afterPasswords} nextLabel={saved === null ? t('welcome.passwords.choose') : undefined}
      later={saved === null ? { label: t('welcome.later'), run: afterPasswords } : undefined}>
      {saved === null ? <ol className="welcome-steps">
        <li><span>{t('welcome.passwords.open', { name })}<strong className="welcome-place">{source && passwordExportPlace(source, t)}</strong></span></li>
        <li><span>{t('welcome.passwords.export')}</span></li>
        <li><span>{t('welcome.passwords.pick')}</span></li>
      </ol> : <>
        <p className="welcome-done"><Check size={18} strokeWidth={2.4} aria-hidden="true" />{t('welcome.passwords.saved', { count: saved })}</p>
        <p className="welcome-note">{t('welcome.passwords.deleteFile')}</p>
      </>}
      {errorLine}
    </WelcomeCard>;
  }
  if (stage === 'extensions') {
    const open = async () => {
      if (!chosen.length) { onDone(); return; }
      setError(''); setBusy(true);
      try {
        await query({ method: 'import.openExtensions', ids: extensions.map(item => item.id).filter(id => chosen.includes(id)) });
        if (alive.current) onDone();
      } catch (e) { if (alive.current) { setError(e instanceof Error ? e.message : String(e)); setBusy(false); } }
    };
    return <WelcomeCard index={index} total={total} title={t('welcome.extensions.title')} detail={t('welcome.extensions.detail', { name })}
      busy={busy} back={() => { setError(''); setStage(locked ? 'locked' : report ? 'done' : 'choose'); }} next={() => void open()}
      later={{ label: t('welcome.import.skip'), run: onDone }}>
      <div className="welcome-types welcome-extensions" role="group" aria-label={t('welcome.extensions.title')}>
        {extensions.map(item => {
          const on = chosen.includes(item.id);
          return <label key={item.id} className="welcome-type" data-on={on}>
            <input type="checkbox" checked={on} onChange={() => setChosen(now => on ? now.filter(id => id !== item.id) : [...now, item.id])} />
            <span className="welcome-check" aria-hidden="true">{on && <Check size={13} strokeWidth={3} />}</span>
            <span className="welcome-type-text"><strong>{item.name}</strong></span>
          </label>;
        })}
      </div>
      {errorLine}
    </WelcomeCard>;
  }

  const more = locked > 0 || extensions.length > 0;
  // Site icons came too, but they are not something a person counts.
  const lines = report ? reportLines({ ...report, favicons: 0 }, t) : [];
  return <WelcomeCard index={index} total={total} title={t('welcome.import.completed', { name })} detail={t(more ? 'welcome.import.moreDetail' : 'welcome.import.doneDetail')}
    next={locked ? () => setStage('locked') : afterPasswords}
    later={{ label: t('welcome.import.another'), run: () => { setReport(undefined); setSource(null); setStage('browsers'); } }}>
    <ul className="welcome-report" data-many={lines.length > 5}>
      {lines.map(line => <li key={line}><Check size={16} strokeWidth={2.4} aria-hidden="true" />{line}</li>)}
    </ul>
    {report?.errors.map(e => <p key={e} className="welcome-note welcome-note-error">{e}</p>)}
    {preview?.notes.map(note => { const line = noteText(note, t); return <p key={line} className="welcome-note">{line}</p>; })}
  </WelcomeCard>;
}
