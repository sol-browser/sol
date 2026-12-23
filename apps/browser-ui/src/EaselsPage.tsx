import { useEffect } from 'react';
import { useMessages } from './i18n';
import { Icon } from './Icon';
import { useEaselList } from './easel-list';
import './history-page.css';
import './easel.css';

// sol://ui/easels.html in a workspace tab (trusted UI profile): the boards kept on this PC, where the
// Library's section cannot be shown (full screen). Native code accepts only easels.* commands here.

export function EaselsPage() {
  const t = useMessages();
  const { boards, deleted, setDeleted, error, run, name, edited } = useEaselList();
  useEffect(() => { document.title = t('easel.list.title'); }, [t]);
  return <main className="history-page easels-page">
    <header className="hp-header">
      <div className="hp-title"><span className="hp-title-icon"><Icon name="easel" /></span>
        <div><h1>{t('easel.list.title')}</h1><p>{t('easel.list.subtitle')}</p></div></div>
      <button type="button" className="hp-button" onClick={() => void run({ method: 'easels.create' })}><Icon name="plus" />{t('easel.new')}</button>
    </header>
    {error && <p className="hp-error" role="alert">{error}</p>}
    {deleted && <p className="easels-deleted" role="status">{t('easel.list.deleted', { name: name(deleted) })}
      <button type="button" className="hp-button" onClick={() => void run({ method: 'easels.restore', id: deleted.id }, () => setDeleted(undefined))}>{t('easel.undo')}</button></p>}
    {boards?.length === 0 && !error && <section className="easels-empty"><h2>{t('easel.list.empty')}</h2><p>{t('easel.list.emptyDetail')}</p></section>}
    {boards && boards.length > 0 && <ul className="easels-list" aria-label={t('easel.list.title')}>{boards.map(board => <li key={board.id}>
      <button type="button" className="easels-open" onClick={() => void run({ method: 'easels.open', id: board.id })}>
        <strong>{name(board)}</strong><span>{edited(board)}</span></button>
      <button type="button" className="easels-delete" title={t('easel.list.delete', { name: name(board) })} aria-label={t('easel.list.delete', { name: name(board) })}
        onClick={() => void run({ method: 'easels.delete', id: board.id }, () => setDeleted(board))}><Icon name="trash" /></button>
    </li>)}</ul>}
  </main>;
}
