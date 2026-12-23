import { useCallback, useEffect, useLayoutEffect, useRef, useState, type CSSProperties } from 'react';
import { request, subscribe, treeCommand, type Command, type Snapshot, type TreeMutation } from './bridge';
import { WorkspaceSidebar } from './WorkspaceSidebar';
import { SidebarResizer } from './SidebarResizer';
import { applyBackdropTint, applyTheme } from './theme-apply';
import { useHoverGuard } from './hover-guard';

/** The floating sidebar (sol://ui/peek.html): the docked sidebar's content in
 * its own owned window, shown from the left edge while the docked one is
 * hidden. Native code slides the window; the sidebar stays right-aligned. */
export function Peek() {
  const [snapshot, setSnapshot] = useState<Snapshot>();
  useLayoutEffect(() => {
    // A never-activated peek uses an opaque stand-in for the workspace's material.
    document.documentElement.dataset.backdropUnder = snapshot?.backdrop ?? 'none';
    applyBackdropTint(snapshot?.backdropTint);
    applyTheme(snapshot?.theme, true, snapshot?.activeSpace ?? '');
    if (!snapshot?.ready || snapshot.windowClosing) return;
    // Acknowledge the committed rows/theme at the real viewport size. Native
    // waits for a compositor frame before sliding the parked window into view.
    const ready = () => window.cefQuery?.({ persistent: false,
      request: JSON.stringify({ method: 'sidebar.ready', revision: snapshot.revision, width: innerWidth, height: innerHeight }),
      onSuccess: () => {}, onFailure: () => {} });
    ready(); window.addEventListener('resize', ready);
    return () => window.removeEventListener('resize', ready);
  }, [snapshot]);
  // Stuck :hover after the pointer crosses into the native page (hover-guard.ts).
  useHoverGuard(true);
  const [error, setError] = useState('');
  const latest = useRef<Snapshot>(undefined);
  const inFlight = useRef(false);
  const apply = useCallback((next: Snapshot) => {
    if (latest.current && next.revision < latest.current.revision) return;
    latest.current = next; setSnapshot(next);
  }, []);
  useEffect(() => subscribe(apply, setError, next=>{latest.current=next;applyTheme(next.theme);}), [apply]);
  async function send(command: Command) {
    setError('');
    try { apply(await request(command)); } catch (e) { setError(e instanceof Error ? e.message : String(e)); }
  }
  async function action(command: TreeMutation) {
    const state = latest.current;
    if (state?.treeRevision === undefined || inFlight.current) return false;
    inFlight.current = true; setError('');
    try { apply(await treeCommand(command, state.treeRevision, apply)); return true; }
    catch (e) { setError(e instanceof Error ? e.message : String(e)); return false; }
    finally { inFlight.current = false; }
  }
  const openPanel = (kind: 'archive' | 'space' | 'spaceTheme' | 'downloads' | 'site' | 'translation', anchor: HTMLElement) => {
    const r = anchor.getBoundingClientRect();
    void send({ method: 'panel.open', kind, x: Math.max(0, Math.round(r.x)), y: Math.max(0, Math.round(r.y)),
      width: Math.max(1, Math.round(r.width)), height: Math.max(1, Math.round(r.height)) });
  };
  if (!snapshot) return null;
  const ready = snapshot.ready && !snapshot.windowClosing;
  const field = snapshot.sidebarBackground;
  return <main className="peek-root" style={{
    '--sidebar-size': `${snapshot.sidebarWidth ?? 256}px`,
    '--peek-field-width': field ? `${field.width}px` : undefined,
    '--peek-field-height': field ? `${field.height}px` : undefined,
    '--peek-field-x': field ? `${-field.x}px` : undefined,
    '--peek-field-y': field ? `${-field.y}px` : undefined,
  } as CSSProperties}>
    <WorkspaceSidebar snapshot={snapshot} surface="floating" command={send} mutate={action} panel={openPanel} />
    <SidebarResizer width={snapshot.sidebarWidth ?? 256} hidden={false} disabled={!ready}
      nativeDragging={snapshot.sidebarResizing}
      viewportWidth={field?.width ?? (snapshot.contentBounds?.width ?? 784) + (snapshot.contentBounds?.x ?? 8) + 8}
      apply={apply} onError={setError} />
    {error && <p className="peek-error" role="alert">{error}</p>}
  </main>;
}
