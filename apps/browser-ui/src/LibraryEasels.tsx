import { useState } from 'react';
import { Plus, Trash2 } from 'lucide-react';
import { useEaselList } from './easel-list';
import { Icon } from './Icon';
import { useMessages } from './i18n';

/** Library → Easels: the boards kept on this PC. Opening one closes the Library, so the board has the window. */
export function LibraryEasels({ revision }: { revision: number }) {
  const t = useMessages();
  const { boards, deleted, setDeleted, error, run, name, edited } = useEaselList(revision);
  const [search, setSearch] = useState('');
  const words = search.trim().toLocaleLowerCase();
  const shown = boards?.filter(board => name(board).toLocaleLowerCase().includes(words)) ?? [];
  return <section className="library-easels" aria-label={t('easel.list.title')}>
    <div className="library-filters library-toolbar">
      <label className="library-search"><Icon name="search" /><input type="search" aria-label={t('easel.list.search')} placeholder={t('easel.list.search')}
        value={search} spellCheck={false} onChange={event => setSearch(event.target.value)} /></label>
      <button type="button" className="library-action" onClick={() => void run({ method: 'easels.create' })}><Plus size={15} strokeWidth={1.9} aria-hidden="true" />{t('easel.new')}</button>
    </div>
    {error && <p className="library-notice" role="alert">{error}</p>}
    {deleted && <p className="library-notice library-easel-deleted" role="status"><span>{t('easel.list.deleted', { name: name(deleted) })}</span>
      <button type="button" className="library-action" onClick={() => void run({ method: 'easels.restore', id: deleted.id }, () => setDeleted(undefined))}>{t('easel.undo')}</button></p>}
    <div className="library-scroll" aria-busy={!boards}>
      {boards && !shown.length ? <div className="library-empty"><Icon name={words ? 'search' : 'easel'} />
        <p>{t(words ? 'easel.list.noMatch' : 'easel.list.empty')}</p>{!words && <small>{t('easel.list.emptyDetail')}</small>}</div>
        : <ul className="library-list">{shown.map(board => <li key={board.id} className="library-boost" data-easel={board.id}>
          <button type="button" className="library-boost-open" onClick={() => void run({ method: 'easels.open', id: board.id })}>
            <span className="library-boost-mark"><Icon name="easel" /></span>
            <span className="library-row-text"><strong>{name(board)}</strong><small>{edited(board)}</small></span></button>
          <span className="library-boost-actions"><button type="button" className="library-icon-button library-boost-delete" aria-label={t('easel.list.delete', { name: name(board) })}
            data-tip={t('easel.list.delete', { name: name(board) })} onClick={() => void run({ method: 'easels.delete', id: board.id }, () => setDeleted(board))}>
            <Trash2 size={15} strokeWidth={1.9} aria-hidden="true" /></button></span>
        </li>)}</ul>}
    </div>
  </section>;
}
