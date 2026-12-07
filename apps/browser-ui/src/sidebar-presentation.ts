import type { DownloadItem, PageTranslation, Snapshot, SpaceInfo, TreeNode } from '../../../packages/browser-contracts/src';
const EMPTY_NODES: TreeNode[] = [];
const EMPTY_SPACES: SpaceInfo[] = [];
export type SidebarSurface = 'docked' | 'floating';
/** The sidebar address layout (Settings > Appearance > Address bar, Zen's single
 * toolbar): no top bar; the sidebar's header holds what it had. Native decides
 * per window (Little Sol keeps its top bar), so this only reads its answer. */
export function usesSidebarAddress(snapshot: Snapshot) {
  return snapshot.sidebarAddressBar === true && !snapshot.littleWindow;
}
/** The top bar's controls as the sidebar header shows them, in both hosts. */
export type SidebarToolbar = {
  url: string; loading: boolean; ready: boolean;
  canGoBack: boolean; canGoForward: boolean; reloadable: boolean;
  /** The docked sidebar is shown: the toggle hides it; in the floating one it pins it. */
  docked: boolean; privateWindow: boolean;
  zoom?: number;
  /** Site controls; absent while a protected service plays (its own controls apply). */
  site?: { camera: boolean; microphone: boolean };
  /** The translate button, while a translation is offered or being checked. */
  translation?: { offer?: PageTranslation; pending: boolean };
  extensions: { id: string; name: string; icon?: string }[];
  /** Downloads of this session (the button appears after the first one). */
  downloads?: { items: DownloadItem[]; started: number };
};
// The memoized sidebar compares props by identity: equal models keep the same object.
const toolbarCache = new Map<SidebarSurface, { key: string; value: SidebarToolbar }>();
function stableToolbar(surface: SidebarSurface, value: SidebarToolbar) {
  const key = JSON.stringify(value);
  const cached = toolbarCache.get(surface);
  if (cached?.key === key) return cached.value;
  toolbarCache.set(surface, { key, value });
  return value;
}
export function sidebarToolbar(snapshot: Snapshot, surface: SidebarSurface): SidebarToolbar | undefined {
  if (!usesSidebarAddress(snapshot)) return undefined;
  const active = snapshot.nodes?.find(node => node.id === snapshot.activeId);
  const offer = snapshot.translationOffer;
  const started = snapshot.downloadsStarted ?? 0;
  return stableToolbar(surface, {
    url: snapshot.url ?? '', ready: !!snapshot.ready && !snapshot.windowClosing,
    loading: !!snapshot.activeId && !!snapshot.isLoading && !snapshot.activeCrashed,
    canGoBack: !!snapshot.canGoBack, canGoForward: !!snapshot.canGoForward, reloadable: !!snapshot.activeId,
    docked: snapshot.sidebarVisible !== false, privateWindow: snapshot.privateWindow === true,
    zoom: snapshot.zoom || undefined,
    site: snapshot.protectedMedia ? undefined : { camera: !!active?.mediaCamera, microphone: !!active?.mediaMicrophone },
    translation: offer?.toolbar || snapshot.translationPending
      ? { offer: snapshot.isLoading ? undefined : offer, pending: !!snapshot.translationPending } : undefined,
    extensions: snapshot.privateWindow ? [] : snapshot.pinnedExtensions ?? [],
    downloads: started > 0 ? { items: snapshot.downloads ?? [], started } : undefined,
  });
}

/** All sidebar state is projected once. Hosts only choose their surface. */
export function sidebarPresentation(snapshot: Snapshot, surface: SidebarSurface) {
  const docked = snapshot.sidebarVisible !== false;
  return {
    nodes: snapshot.nodes ?? EMPTY_NODES, treeRevision: snapshot.treeRevision ?? 0,
    activeId: snapshot.activeId ?? '', busy: !snapshot.ready || !!snapshot.windowClosing,
    hidden: !!snapshot.libraryOpen || (surface === 'docked' && !docked),
    activeSurface: !snapshot.libraryOpen && (surface === 'docked' ? docked : !docked),
    standalone: snapshot.windowKind === 'standalone',
    toolbar: sidebarToolbar(snapshot, surface),
    newTabShortcut: snapshot.shortcutLabels?.newTab,
    media: snapshot.media, spaces: snapshot.spaces ?? EMPTY_SPACES,
    activeSpace: snapshot.activeSpace ?? '', request: snapshot.sidebarRequest,
    updateReady: snapshot.updateReady,
    /** A split pane carried over the sidebar: the row it will become is shown below its group. */
    splitLeaving: snapshot.splitView?.leaving,
  };
}
