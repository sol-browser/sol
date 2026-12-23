import { useEffect, useState } from 'react';
import { Ellipsis, Paintbrush, Trash2 } from 'lucide-react';
import { Icon } from './Icon';
import { useMessages, type MessageId } from './i18n';
import { LibrarySelect } from './LibrarySelect';
import { SiteMark } from './SiteMark';
import { boostParts, filterBoosts, parseLibraryBoosts, type LibraryBoost } from './library-boosts-model';

type Command = { method: 'library.getBoosts' } |
  { method: 'library.boostToggle' | 'library.boostDelete' | 'library.boostEdit' | 'library.boostExport'; host: string; id: string };

// Saving waits for the Save dialog, so it has no timeout.
function boostRequest(command: Command) {
  return new Promise<LibraryBoost[]>((resolve, reject) => {
    if (!window.cefQuery) { reject(new Error('Native bridge unavailable')); return; }
    let query = -1;
    const timeout = command.method === 'library.boostExport' ? 0 : window.setTimeout(() => {
      if (query >= 0) window.cefQueryCancel?.(query);
      reject(new Error('Native request timed out'));
    }, 5000);
    query = window.cefQuery({ request: JSON.stringify(command), persistent: false, onSuccess: raw => {
      clearTimeout(timeout);
      try { resolve(parseLibraryBoosts(JSON.parse(raw))); } catch (error) { reject(error); }
    }, onFailure: (code, message) => { clearTimeout(timeout); reject(new Error(`${code}: ${message}`)); } });
  });
}

const PART: Record<'color' | 'font' | 'css' | 'focus', MessageId> = {
  color: 'library.boostColors', font: 'library.boostText', css: 'library.boostCss', focus: 'library.boostFocus' };

/** Library → Boosts, after Zen's: every Boost, its switch, edit (the site opens with its editor), save to a file, delete. */
export function LibraryBoosts() {
  const t = useMessages();
  const [boosts, setBoosts] = useState<LibraryBoost[]>();
  const [search, setSearch] = useState('');
  const [error, setError] = useState('');
  const run = (command: Command) => {
    setError('');
    return boostRequest(command).then(setBoosts, failure => setError(failure instanceof Error ? failure.message : String(failure)));
  };
  useEffect(() => { void run({ method: 'library.getBoosts' }); }, []);
  const shown = boosts ? filterBoosts(boosts, search) : [];
  const describe = (boost: LibraryBoost) => [boost.host, ...boostParts(boost).map(part =>
    part.key === 'zaps' ? t('library.boostZaps', { count: part.count }) : t(PART[part.key]))].join(' · ');

  return <section className="library-boosts" aria-label={t('library.boosts')}>
    <div className="library-toolbar">
      <label className="library-search"><Icon name="search" /><input type="search" aria-label={t('library.boostsSearch')} placeholder={t('library.boostsSearch')}
        value={search} onChange={event => setSearch(event.target.value)} /></label>
    </div>
    {error && <p className="library-notice" role="alert">{error}</p>}
    <div className="library-scroll" aria-busy={!boosts}>
      {boosts && !shown.length ? <div className="library-empty">
        {search.trim() ? <Icon name="search" /> : <Paintbrush size={22} strokeWidth={1.6} aria-hidden="true" />}
        <p>{t(search.trim() ? 'library.boostsNoMatch' : 'library.boostsEmpty')}</p></div>
        : <ul className="library-list library-boost-list">{shown.map(boost => {
          const key = { host: boost.host, id: boost.id };
          // Zen: a row of a Boost that is on opens it for editing; one that is off turns it on.
          return <li key={`${boost.host}/${boost.id}`} className="library-boost" data-active={boost.active}>
            <button type="button" className="library-boost-open" title={t(boost.active ? 'library.boostEditHint' : 'library.boostTurnOnHint')}
              onClick={() => void run({ method: boost.active ? 'library.boostEdit' : 'library.boostToggle', ...key })}>
              <span className="library-boost-mark"><SiteMark node={{ url: `https://${boost.host}/`, currentUrl: `https://${boost.host}/`, live: false, favicon: '' }} /></span>
              <span className="library-row-text"><strong>{boost.name}</strong><small>{describe(boost)}</small></span>
            </button>
            <span className="library-boost-actions">
              <button type="button" className="library-icon-button library-boost-delete" aria-label={t('library.boostDeleteNamed', { name: boost.name })}
                data-tip={t('boost.delete')} onClick={() => void run({ method: 'library.boostDelete', ...key })}><Trash2 size={15} strokeWidth={1.9} aria-hidden="true" /></button>
              <LibrarySelect className="library-icon-button" label={t('downloads.moreNamed', { name: boost.name })} value="" align="end" width={220}
                trigger={<Ellipsis size={16} strokeWidth={2} aria-hidden="true" />}
                choices={[{ value: 'edit', label: t('site.boostEdit') }, { value: 'export', label: t('boost.save') }, { value: 'delete', label: t('boost.delete'), group: ' ' }]}
                onChange={value => void run({ method: value === 'edit' ? 'library.boostEdit' : value === 'export' ? 'library.boostExport' : 'library.boostDelete', ...key })} />
              <label className="library-boost-switch" title={t(boost.active ? 'site.boostTurnOff' : 'site.boostTurnOn')}>
                <input type="checkbox" role="switch" className="library-switch" checked={boost.active} aria-label={t(boost.active ? 'site.boostTurnOffNamed' : 'site.boostTurnOnNamed', { name: boost.name })}
                  onChange={() => void run({ method: 'library.boostToggle', ...key })} /></label>
            </span>
          </li>;
        })}</ul>}
    </div>
  </section>;
}
