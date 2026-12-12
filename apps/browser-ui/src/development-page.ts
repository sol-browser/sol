// Developer mode (docs/developer-mode.md). Native decides which pages are in it
// (windows/developer_mode.h, the snapshot's developerPage); this only formats
// their address as a developer reads it.

/** The toolbar keeps the exact address. Sidebar labels include the port. */
export function developerLocation(url: string) {
  try {
    const parsed = new URL(url);
    if (parsed.username || parsed.password || !['http:', 'https:'].includes(parsed.protocol)) return undefined;
    return { address: parsed.href, label: parsed.host.replace(/^www\./u, '') };
  } catch { return undefined; }
}
