// Site settings shown in the Arc-style site popover. Native code owns the
// values (Chromium content settings); this only validates and labels them.
export type SiteValue = 'ask' | 'allow' | 'block';
export type PermissionKey = 'camera' | 'microphone' | 'location' | 'notifications' | 'clipboard' | 'popups';
export type SitePermission = { key: PermissionKey; value: SiteValue };
export type SiteInfo = { origin: string; media: { camera: boolean; microphone: boolean }; permissions: SitePermission[];
  /** Automatic Picture-in-Picture for this site (its own switch, else the profile default). */
  autoPip?: boolean;
  /** Developer mode for this site (absent while the setting is off or on non-web pages). */
  developer?: boolean;
  /** This host's Boosts (Zen's model: named, at most one active); absent on pages that cannot have one. */
  boost?: SiteBoost;
  /** The page is shown in reader mode (docs/reader-mode.md). */
  reader?: boolean;
  /** This site's tab volume in percent, 0 to 200 (absent when the engine cannot set it). */
  volume?: number };
export const VOLUME = { min: 0, max: 200, step: 5, normal: 100 } as const;
export const READER_FONTS = ['serif', 'sans'] as const;
export const READER_WIDTHS = ['narrow', 'medium', 'wide'] as const;
export const READER_SPACINGS = ['compact', 'normal', 'loose'] as const;
export const READER_THEMES = ['sol', 'light', 'sepia', 'dark'] as const;
export const READER_SIZE = { min: 14, max: 32, step: 2 } as const;
export type ReaderSettings = { font: typeof READER_FONTS[number]; size: number; width: typeof READER_WIDTHS[number];
  spacing: typeof READER_SPACINGS[number]; theme: typeof READER_THEMES[number] };
export function parseReaderSettings(value: unknown): ReaderSettings {
  const ok = (list: readonly string[], v: unknown): v is string => typeof v === 'string' && list.includes(v);
  if (!object(value) || Object.keys(value).length !== 5 || !ok(READER_FONTS, value.font) || !ok(READER_WIDTHS, value.width)
    || !ok(READER_SPACINGS, value.spacing) || !ok(READER_THEMES, value.theme) || !Number.isInteger(value.size)
    || (value.size as number) < READER_SIZE.min || (value.size as number) > READER_SIZE.max) throw new Error('Invalid reader settings');
  return { font: value.font, size: value.size as number, width: value.width, spacing: value.spacing, theme: value.theme } as ReaderSettings;
}
export type SiteBoostEntry = { id: string; name: string; active: boolean };
export type SiteBoost = { host: string; boosts: SiteBoostEntry[] };

// Pop-ups have no "ask" state in Chrome.
export const PERMISSIONS: Record<PermissionKey, { label: string; values: SiteValue[] }> = {
  camera: { label: 'Camera', values: ['ask', 'allow', 'block'] },
  microphone: { label: 'Microphone', values: ['ask', 'allow', 'block'] },
  location: { label: 'Location', values: ['ask', 'allow', 'block'] },
  notifications: { label: 'Notifications', values: ['ask', 'allow', 'block'] },
  clipboard: { label: 'Clipboard', values: ['ask', 'allow', 'block'] },
  popups: { label: 'Pop-ups and redirects', values: ['allow', 'block'] },
};
export const VALUE_LABELS: Record<SiteValue, string> = { ask: 'Ask', allow: 'Allow', block: 'Block' };

const object = (value: unknown): value is Record<string, unknown> => typeof value === 'object' && value !== null && !Array.isArray(value);

export function parseSiteInfo(value: unknown): SiteInfo {
  if (!object(value) || typeof value.origin !== 'string' || value.origin.length > 300 || !object(value.media)
    || typeof value.media.camera !== 'boolean' || typeof value.media.microphone !== 'boolean' || !Array.isArray(value.permissions))
    throw new Error('Invalid site settings');
  if (value.origin && !/^https?:\/\/[^/\s]+\/$/.test(value.origin)) throw new Error('Invalid site origin');
  const seen = new Set<string>();
  const permissions = value.permissions.map(item => {
    if (!object(item) || typeof item.key !== 'string' || !(item.key in PERMISSIONS) || seen.has(item.key)) throw new Error('Invalid site permission');
    const key = item.key as PermissionKey; seen.add(key);
    if (!PERMISSIONS[key].values.includes(item.value as SiteValue)) throw new Error('Invalid site permission value');
    return { key, value: item.value as SiteValue };
  });
  if (!value.origin && permissions.length) throw new Error('Permissions without a site');
  if (value.autoPip !== undefined && typeof value.autoPip !== 'boolean') throw new Error('Invalid picture-in-picture setting');
  if (value.developer !== undefined && typeof value.developer !== 'boolean') throw new Error('Invalid developer mode setting');
  if (value.reader !== undefined && value.reader !== true) throw new Error('Invalid reader mode state');
  if (value.volume !== undefined && (!Number.isInteger(value.volume) || (value.volume as number) < VOLUME.min || (value.volume as number) > VOLUME.max))
    throw new Error('Invalid site volume');
  let boost: SiteBoost | undefined;
  if (value.boost !== undefined) {
    const b = value.boost;
    if (!object(b) || typeof b.host !== 'string' || !/^[a-z0-9.-]{1,253}$/.test(b.host) || !Array.isArray(b.boosts) || b.boosts.length > 20)
      throw new Error('Invalid Boost');
    const boosts = b.boosts.map(item => {
      if (!object(item) || typeof item.id !== 'string' || !/^[0-9a-f]{16}$/.test(item.id) || typeof item.name !== 'string' || item.name.length > 120 ||
          typeof item.active !== 'boolean') throw new Error('Invalid Boost');
      return { id: item.id, name: item.name, active: item.active };
    });
    if (boosts.filter(item => item.active).length > 1) throw new Error('Invalid Boost');
    boost = { host: b.host, boosts };
  }
  return { origin: value.origin, media: { camera: value.media.camera, microphone: value.media.microphone }, permissions,
    ...(typeof value.autoPip === 'boolean' ? { autoPip: value.autoPip } : {}),
    ...(typeof value.developer === 'boolean' ? { developer: value.developer } : {}), ...(boost ? { boost } : {}),
    ...(value.reader === true ? { reader: true } : {}),
    ...(typeof value.volume === 'number' ? { volume: value.volume } : {}) };
}

export function siteHost(origin: string) {
  try { return new URL(origin).host.replace(/^www\./, ''); } catch { return ''; }
}
export const isSecure = (origin: string) => origin.startsWith('https://');
// Chrome's defaults: pop-ups blocked, everything else asks.
export const defaultValue = (key: PermissionKey): SiteValue => key === 'popups' ? 'block' : 'ask';
export const isCustomized = (site: SiteInfo) => site.permissions.some(p => p.value !== defaultValue(p.key));

// Installed extensions listed in the site popover (native catalog of the web profile).
export type SiteExtension = { id: string; name: string; icon: string; popup: boolean; options: boolean; action: boolean };
export function parseExtensions(value: unknown): SiteExtension[] {
  if (!Array.isArray(value) || value.length > 100) throw new Error('Invalid extensions');
  const seen = new Set<string>();
  return value.map(item => {
    if (!object(item) || typeof item.id !== 'string' || !/^[a-p]{32}$/.test(item.id) || seen.has(item.id)
      || typeof item.name !== 'string' || !item.name || item.name.length > 80 || typeof item.icon !== 'string'
      || typeof item.popup !== 'boolean' || typeof item.options !== 'boolean' || (item.action !== undefined && typeof item.action !== 'boolean')) throw new Error('Invalid extension');
    // Only PNG data from the native catalog; anything else falls back to a letter.
    if (item.icon && (!item.icon.startsWith('data:image/png;base64,') || item.icon.length > 800_000 || !/^[A-Za-z0-9+/=]*$/.test(item.icon.slice(22))))
      throw new Error('Invalid extension icon');
    seen.add(item.id);
    return { id: item.id, name: item.name, icon: item.icon, popup: item.popup, options: item.options, action: item.action === true };
  });
}

// The built-in ad blocker on the visible page (apps/desktop/src/app/content_blocker_settings.h).
export type SiteBlocker = { available: boolean; enabled: boolean; blocked: number };
export function parseSiteBlocker(value: unknown): SiteBlocker | undefined {
  if (typeof value !== 'object' || value === null) return undefined;
  const v = value as Record<string, unknown>;
  if (v.available !== true) return undefined;
  const blocked = typeof v.blocked === 'number' && Number.isFinite(v.blocked) && v.blocked >= 0 ? Math.floor(v.blocked) : 0;
  return { available: true, enabled: v.enabled === true, blocked };
}
