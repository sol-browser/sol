import type { Command, Snapshot, TreeMutation } from '../../../packages/browser-contracts/src';
import { StableSidebar, type SidebarProps } from './Sidebar';
import { sidebarPresentation, type SidebarSurface } from './sidebar-presentation';
import { request } from './bridge';
import type { ToolbarPanel } from './SidebarToolbar';
import { useDownloadArrivalRecord } from './DownloadFlight';
const NO_DOWNLOADS: NonNullable<Snapshot['downloads']> = [];
type Props = {
  snapshot: Snapshot; surface: SidebarSurface;
  command: (command: Command) => void;
  mutate: (command: TreeMutation) => Promise<boolean>;
  panel: (kind: 'archive' | 'space' | 'spaceTheme' | ToolbarPanel, anchor: HTMLElement) => void;
};
/** Shared connection to state/actions: neither host binds Sidebar props itself. */
export function WorkspaceSidebar({ snapshot, surface, command, mutate, panel }: Props) {
  // Both hosts: the download flight's record of what this document has seen.
  useDownloadArrivalRecord(snapshot.downloadsStarted ?? 0, snapshot.downloads ?? NO_DOWNLOADS);
  const props = {
    ...sidebarPresentation(snapshot, surface),
    integrations: snapshot.integrations,
    xUnread: snapshot.xUnread,
    whatsappUnread: snapshot.whatsappUnread,
    redditUnread: snapshot.redditUnread,
    mailUnread: snapshot.privateWindow ? undefined : snapshot.mailUnread,
    meetings: snapshot.privateWindow ? undefined : snapshot.meetings,
    meetingAction: (method, {id, revision, index}) => command({ method, id, revision, index }),
    toolbarCommand: command,
    toolbarPanel: (kind: ToolbarPanel, anchor: HTMLElement) => panel(kind, anchor),
    openNewTab: () => command({ method: 'browser.shortcut', action: 'newTab' }),
    previewIntegration: (id: string, anchor: HTMLElement, pull?: string) => {
      if (snapshot.privateWindow) return;
      const r = anchor.getBoundingClientRect();
      void request({ method: 'integration.preview', id, ...(pull ? { pull } : {}), x: Math.round(r.x), y: Math.round(r.y), width: Math.round(r.width), height: Math.round(r.height) }).catch(() => {});
    },
    action: mutate,
    openArchive: (anchor: HTMLElement) => panel('archive', anchor),
    openLibrary: snapshot.privateWindow ? undefined : () => command({ method: 'library.setOpen', open: true }),
    tabCommand: command,
    openDroppedFiles: () => command({ method: 'workspace.openDroppedFiles' }),
    editSpace: (anchor: HTMLElement) => panel('space', anchor),
    spaceTheme: (anchor: HTMLElement) => panel('spaceTheme', anchor),
    profiles: snapshot.privateWindow ? undefined : snapshot.profiles,
    activeProfile: snapshot.activeProfile,
    restartToUpdate: () => command({ method: 'browser.restartToUpdate' }),
  } satisfies SidebarProps & Record<keyof SidebarProps, unknown>;
  // Record makes even a newly added optional prop a compile error until this
  // shared binding handles it. Future features cannot silently omit one host.
  return <StableSidebar {...props} />;
}
