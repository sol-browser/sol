/** Polls native code with |queryParameters| (a passive query answering "true"
 * while the pointer is still where the caller cares about) every |interval| ms;
 * |onLeave| runs once on any other answer, a failure or no answer in 500 ms.
 * DOM mouse-leave can be lost when the pointer crosses into a native page HWND,
 * so watches that must end use this instead. No coordinates leave native code. */
export function watchNativePointerLeave(onLeave: () => void, queryParameters: () => object, interval = 32): () => void {
  if (!window.cefQuery) return () => {};
  let stopped = false, query = -1;
  let timer: ReturnType<typeof setTimeout>;
  let timeout: ReturnType<typeof setTimeout>;
  const leave = () => { if (!stopped) { stopped = true; clearTimeout(timer); clearTimeout(timeout); onLeave(); } };
  const poll = () => {
    if (stopped) return;
    timeout = setTimeout(leave, 500);
    query = window.cefQuery!({ persistent: false, request: JSON.stringify(queryParameters()),
      onSuccess: raw => {
        clearTimeout(timeout); query = -1;
        if (stopped) return;
        if (raw !== 'true') leave(); else timer = setTimeout(poll, interval);
      }, onFailure: () => { clearTimeout(timeout); query = -1; leave(); } });
  };
  timer = setTimeout(poll, interval);
  return () => { stopped = true; clearTimeout(timer); clearTimeout(timeout); if (query >= 0) window.cefQueryCancel?.(query); };
}
