import { useEffect } from 'react';
import { watchNativePointerLeave } from './native-pointer.ts';

/** How often the guard asks while the pointer is over the chrome (ms). */
export const HOVER_GUARD_INTERVAL = 120;

/** The chrome's hover states (:hover on toolbar buttons, a tab's close button)
 * can stay after the pointer leaves for the native page: crossing into another
 * native window, or letting go of a button held while it moved away, can skip
 * Chromium's mouse-leave (user, 2026-12-21). While the pointer is in this
 * document, native code is asked now and then whether it is still over this
 * document's window; when it is not, native gives the document the mouse-leave
 * it missed (workspace.pointerGuard) and the watch ends until the pointer
 * comes back. A DOM leave that does arrive ends it as well. */
export function installHoverGuard(target: Document = document): () => void {
  let stop: (() => void) | undefined;
  const end = () => { stop?.(); stop = undefined; };
  const over = (event: PointerEvent) => {
    if (stop || event.pointerType !== 'mouse') return;
    stop = watchNativePointerLeave(() => { stop = undefined; }, () => ({ method: 'workspace.pointerGuard' }), HOVER_GUARD_INTERVAL);
  };
  // pointerout with no related target: the pointer left the document normally.
  const out = (event: PointerEvent) => { if (!event.relatedTarget) end(); };
  target.addEventListener('pointerover', over, true);
  target.addEventListener('pointerout', out, true);
  return () => { target.removeEventListener('pointerover', over, true); target.removeEventListener('pointerout', out, true); end(); };
}

/** The shell (workspace windows) and the floating sidebar install it; nothing else asks. */
export function useHoverGuard(enabled: boolean) {
  useEffect(() => (enabled ? installHoverGuard() : undefined), [enabled]);
}
