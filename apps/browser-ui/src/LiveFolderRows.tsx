import type { ReactNode } from 'react';
import type { LiveFolder, LiveFolderRow, TreeNode } from '../../../packages/browser-contracts/src/index';
import { FolderGlyph } from './FolderGlyph';
import { Icon } from './Icon';
import { useMessages } from './i18n';

/** A GitHub Live Folder's rows under its tabs (docs/live-folders.md): review requests, then the
 *  user's own pull requests. A row opened in a tab is drawn as that tab, in the row's place.
 *  Rows are addressed by key only; native opens the URL GitHub gave it. */
export function LiveFolderRows({ folder, live, tabs, busy, renderTab, open, signIn, refresh, hover, leave }: {
  folder: TreeNode; live: LiveFolder; tabs: Map<string, TreeNode>; busy: boolean;
  hover: (key: string, anchor: HTMLElement) => void; leave: () => void;
  renderTab: (tab: TreeNode, key: string) => ReactNode; open: (key: string) => void; signIn: () => void; refresh: () => void;
}) {
  const t = useMessages();
  // Every entry is a row of the folder's own list with a motion key, so it flies out of the
  // folder on expand and back in on collapse like the folder's tabs (useSidebarMotion.ts).
  const motion = (part: string) => `live-${folder.id}-${part}`;
  const status = (text: string, action?: ReactNode) =>
    <li className="tree-node live-status" key="live-status"><div className="tree-row live-row live-note" data-live-status={live.status} data-motion-key={motion('status')}>
      <span className="node-title">{text}</span>{action}</div></li>;
  if (live.status === 'signedOut') {
    return <li className="tree-node live-status" key="live-status"><div className="tree-row live-row" data-live-status="signedOut" data-motion-key={motion('status')}>
      <span className="node-icon" aria-hidden="true"><FolderGlyph id="live-github" size={15} /></span>
      <button type="button" className="node-name live-sign-in" disabled={busy} onClick={signIn}><span className="node-title">{t('sidebar.live.signIn')}</span></button>
    </div></li>;
  }
  const retry = <button type="button" className="row-action live-retry" disabled={busy || live.loading} aria-label={t('native.sidebar.RefreshLiveFolder')}
    data-tip={t('native.sidebar.RefreshLiveFolder')} onClick={refresh}><Icon name="reload" /></button>;
  if (!live.rows.length) {
    if (live.status === 'failed') return <>{status(t('sidebar.live.failed'), retry)}</>;
    return <>{status(live.status === 'loading' || live.loading ? t('sidebar.live.loading') : t('sidebar.live.empty'))}</>;
  }
  const item = (row: LiveFolderRow) => {
    const tab = row.tabId ? tabs.get(row.tabId) : undefined;
    if (tab) return renderTab(tab, row.key);
    return <li className="tree-node live-item" key={row.key} data-live-key={row.key}>
      <div className="tree-row live-row" data-pull={row.key}
        onPointerEnter={e => { if (e.pointerType !== 'touch' && !e.buttons) hover(row.key, e.currentTarget); }}
        onPointerLeave={leave} onPointerDown={leave} data-new={row.isNew === true} data-draft={row.draft === true} data-motion-key={motion(row.key)}>
        {/* The same icon cell as a tab row's, so rows and opened tabs line up. */}
        <button type="button" className="node-icon" tabIndex={-1} aria-hidden="true" disabled={busy} onClick={() => open(row.key)}>
          <Icon name={row.draft ? 'pullRequestDraft' : 'pullRequest'} />
        </button>
        <button type="button" className="node-name" disabled={busy}
          aria-label={`${row.title}, ${row.repo} #${row.number}${row.draft ? `, ${t('sidebar.live.draft')}` : ''}`}
          onClick={() => open(row.key)}>
          <span className="live-label"><span className="node-title">{row.title}</span><small>{row.author ? '@' + row.author : row.repo} · #{row.number}</small></span>
        </button>
      </div>
    </li>;
  };
  const section = (group: LiveFolderRow['group'], label: string) => {
    const rows = live.rows.filter(row => row.group === group);
    if (!rows.length) return null;
    return [<li className="tree-node live-heading-node" key={`live-${group}`} data-live-group={group}>
      <div className="tree-row live-heading" role="heading" aria-level={3} data-motion-key={motion(group)}>{label}</div>
    </li>, ...rows.map(item)];
  };
  return <>
    {section('review', t('sidebar.live.review'))}
    {section('mine', t('sidebar.live.mine'))}
    {live.status === 'failed' && status(t('sidebar.live.failed'), retry)}
  </>;
}

/** The count a collapsed GitHub Live Folder shows: pull requests waiting for the user's review. */
export function LiveFolderBadge({ live }: { live: LiveFolder }) {
  const t = useMessages();
  return <>
    {live.status === 'failed' && <span className="live-alert" role="img" aria-label={t('sidebar.live.failed')} data-tip={t('sidebar.live.failed')}><Icon name="alert" /></span>}
    {live.reviewCount > 0 && <span className="live-count" role="status" aria-label={t('sidebar.live.reviewCount', { count: live.reviewCount })}>{live.reviewCount}</span>}
  </>;
}
