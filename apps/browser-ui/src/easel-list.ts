import { useCallback, useEffect, useState } from 'react';
import { useMessages } from './i18n';
import { nativeQuery } from './native-query';

export type BoardRow = { id: string; title: string; updatedAt: number };

export function parseBoards(source: string): BoardRow[] {
  const value = JSON.parse(source) as { boards?: unknown };
  if (!Array.isArray(value.boards)) throw new Error('Invalid list of Easels');
  return value.boards.filter((row): row is BoardRow => typeof row?.id === 'string' && typeof row.title === 'string' && typeof row.updatedAt === 'number');
}

/** The boards kept on this PC, for the Library's section and for sol://easels. Read again when |revision| changes
 *  and whenever the document is shown, as boards change in their own tabs. */
export function useEaselList(revision = 0) {
  const t = useMessages();
  const [boards, setBoards] = useState<BoardRow[]>();
  const [deleted, setDeleted] = useState<BoardRow>();
  const [error, setError] = useState('');
  const load = useCallback(async () => {
    try { setBoards(parseBoards(await nativeQuery({ method: 'easels.list' }))); setError(''); }
    catch (e) { setBoards(old => old ?? []); setError(String(e).includes('403') ? t('easel.unavailable') : String(e)); }
  }, [t]);
  useEffect(() => { void load(); }, [load, revision]);
  useEffect(() => {
    const shown = () => { if (document.visibilityState === 'visible') void load(); };
    document.addEventListener('visibilitychange', shown); window.addEventListener('focus', shown);
    return () => { document.removeEventListener('visibilitychange', shown); window.removeEventListener('focus', shown); };
  }, [load]);
  async function run(command: object, after?: () => void) {
    try { await nativeQuery(command); } catch (e) { setError(String(e)); return; }
    after?.(); await load();
  }
  const when = new Intl.DateTimeFormat(document.documentElement.lang || 'en', { dateStyle: 'medium', timeStyle: 'short' });
  return { boards, deleted, setDeleted, error, run, name: (board: BoardRow) => board.title || t('easel.untitled'),
    edited: (board: BoardRow) => t('easel.list.edited', { when: when.format(board.updatedAt) }) };
}
