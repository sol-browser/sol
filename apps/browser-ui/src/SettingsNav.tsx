import { useRef, type KeyboardEvent, type RefObject } from 'react';
import { Archive, ChevronRight, FlaskConical, Info, Keyboard, Languages, MonitorPlay, Palette, Puzzle, Search, Settings2, ShieldCheck, UserRound, X, type LucideIcon } from 'lucide-react';
import { useMessages } from './i18n';
import { pageTitles, sectionOf, type PageId, type SectionId, type SettingsSection } from './settings-catalog';

const icons: Record<SectionId, LucideIcon> = { general: Settings2, tabs: Archive, appearance: Palette, search: Search, blocker: ShieldCheck,
  languages: Languages, profiles: UserRound, integrations: Puzzle, protectedMedia: MonitorPlay, keyboard: Keyboard, releases: Info };

type Props = {
  sections: readonly SettingsSection[]; page: PageId; expanded?: SectionId;
  term: string; field: RefObject<HTMLInputElement | null>;
  onTerm: (term: string) => void; onMove: (step: 1 | -1) => void; onEnter: () => void;
  onOpen: (page: PageId) => void; onExpand: (section?: SectionId) => void;
};
/** The search field and the sections: a two-level tree with one section open at a time. */
export function SettingsNav({ sections, page, expanded, term, field, onTerm, onMove, onEnter, onOpen, onExpand }: Props) {
  const t = useMessages();
  const tree = useRef<HTMLDivElement>(null);
  const searching = !!term.trim();
  const current = sectionOf(page).id;

  function choose(section: SettingsSection) {
    if (section.pages.length > 1 && expanded === section.id && !searching) onExpand(undefined);
    else onOpen(section.pages[0]);
  }
  function searchKey(event: KeyboardEvent<HTMLInputElement>) {
    if (event.key === 'Escape' && term) { event.preventDefault(); onTerm(''); }
    else if (event.key === 'Enter' && searching) { event.preventDefault(); onEnter(); }
    else if ((event.key === 'ArrowDown' || event.key === 'ArrowUp') && searching) { event.preventDefault(); onMove(event.key === 'ArrowDown' ? 1 : -1); }
  }
  function treeKey(event: KeyboardEvent<HTMLDivElement>) {
    const item = (event.target as HTMLElement).closest<HTMLElement>('[role=treeitem]');
    if (!item || !tree.current) return;
    const items = [...tree.current.querySelectorAll<HTMLElement>('[role=treeitem]')].filter(other => !other.closest('[data-open=false]'));
    const at = items.indexOf(item), section = sections.find(({ id, pages }) => pages.length > 1 && id === item.dataset.section);
    const parent = item.closest<HTMLElement>('[data-branch]')?.dataset.branch;
    const target = { ArrowDown: items[at + 1], ArrowUp: items[at - 1], Home: items[0], End: items.at(-1) }[event.key];
    if (target) target.focus();
    else if (event.key === 'ArrowRight' && section) { if (expanded === section.id) items[at + 1]?.focus(); else onExpand(section.id); }
    else if (event.key === 'ArrowLeft' && section && expanded === section.id) onExpand(undefined);
    else if (event.key === 'ArrowLeft' && parent) tree.current.querySelector<HTMLElement>(`[data-section="${parent}"]`)?.focus();
    else return;
    event.preventDefault();
  }

  // One item is in the Tab order: the open page, or its section while that is folded.
  const tabStop = sectionOf(page).pages.length > 1 && expanded === current ? page : undefined;
  return <aside className="settings-nav">
    <div className="settings-find"><Search size={15} strokeWidth={1.8} />
      <input ref={field} type="search" value={term} placeholder={t('settings.search.placeholder')} aria-label={t('settings.search.placeholder')}
        maxLength={100} autoComplete="off" spellCheck={false} onChange={event => onTerm(event.target.value)} onKeyDown={searchKey} />
      {term && <button type="button" aria-label={t('settings.search.clear')} onClick={() => { onTerm(''); field.current?.focus(); }}><X size={14} /></button>}
    </div>
    <div className="settings-tree" ref={tree} role="tree" tabIndex={-1} aria-label={t('settings.title')} onKeyDown={treeKey}>
      {sections.map(section => {
        const { id, title, pages } = section, Glyph = icons[id], branch = pages.length > 1, open = expanded === id;
        const here = current === id && !searching;
        return <div key={id} role="none">
          <button type="button" role="treeitem" className="settings-item" data-section={id} aria-level={1} aria-expanded={branch ? open : undefined}
            aria-selected={here && !branch} aria-current={here && !branch ? 'page' : undefined} data-within={(here && branch) || undefined}
            tabIndex={current === id && !tabStop ? 0 : -1} onClick={() => choose(section)}>
            <Glyph size={17} strokeWidth={1.7} /><span>{t(title)}</span>
            {id === 'protectedMedia' && <FlaskConical className="settings-experimental" size={13} strokeWidth={1.8}
              role="img" aria-label={t('settings.protected.experimental')}><title>{t('settings.protected.experimental')}</title></FlaskConical>}
            {branch && <ChevronRight className="settings-arrow" size={13} />}
          </button>
          {branch && <div className="settings-branch" role="group" aria-label={t(title)} data-branch={id} data-open={open}><div>
            {pages.map(item => <button type="button" key={item} role="treeitem" className="settings-item" data-subsection={item} aria-level={2}
              aria-selected={here && page === item} aria-current={here && page === item ? 'page' : undefined}
              tabIndex={tabStop === item ? 0 : -1} onClick={() => onOpen(item)}><span>{t(pageTitles[item])}</span></button>)}
          </div></div>}
        </div>;
      })}
    </div>
  </aside>;
}
