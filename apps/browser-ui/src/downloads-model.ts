import type { DownloadItem } from '../../../packages/browser-contracts/src';

import type { Translate } from './i18n.ts';

const units = ['B', 'KB', 'MB', 'GB', 'TB'];
export function formatBytes(bytes: number) {
  if (!Number.isFinite(bytes) || bytes < 0) return '';
  let value = bytes, unit = 0;
  while (value >= 1024 && unit < units.length - 1) { value /= 1024; ++unit; }
  // 0.9 MB, 12 MB, 4.2 GB: one decimal only while it carries information.
  const digits = unit === 0 || value >= 10 ? 0 : 1;
  return `${value.toFixed(digits)} ${units[unit]}`;
}

export const isActive = (d: DownloadItem) => d.state === 'in_progress' || d.state === 'paused';

/** 0..1, or undefined when the server did not send a size. */
export function fraction(d: DownloadItem) {
  if (d.state === 'complete') return 1;
  return d.total > 0 ? Math.min(1, d.received / d.total) : undefined;
}

function remaining(d: DownloadItem) {
  if (d.total <= 0 || d.speed <= 0) return '';
  const seconds = Math.ceil((d.total - d.received) / d.speed);
  if (seconds < 60) return `${seconds} s`;
  if (seconds < 3600) return `${Math.ceil(seconds / 60)} min`;
  return `${Math.floor(seconds / 3600)} h ${Math.ceil((seconds % 3600) / 60)} min`;
}

export function statusLine(d: DownloadItem, t?: Translate) {
  const done = formatBytes(d.received), total = d.total > 0 ? formatBytes(d.total) : '';
  switch (d.state) {
    // Compact: the row also holds pause/cancel buttons.
    case 'in_progress': return [total ? `${done} / ${total}` : done, d.speed > 0 ? `${formatBytes(d.speed)}/s` : '', remaining(d)].filter(Boolean).join(' · ');
    case 'paused': {
      const size = total ? `${done} / ${total}` : done;
      return t?.('downloads.paused', { size }) ?? `Paused · ${size}`;
    }
    case 'complete': return [formatBytes(d.total > 0 ? d.total : d.received), d.origin].filter(Boolean).join(' · ');
    case 'canceled': return t?.('downloads.canceled') ?? 'Canceled';
    case 'interrupted': return t?.('downloads.interrupted') ?? 'Failed — the download was interrupted';
  }
}

/** Short uppercase extension for the file badge ("PDF", "ZIP"), or a generic mark. */
export function extensionLabel(name: string) {
  const dot = name.lastIndexOf('.');
  const extension = dot > 0 ? name.slice(dot + 1) : '';
  return /^[a-z0-9]{1,4}$/i.test(extension) ? extension.toUpperCase() : 'FILE';
}

/** Stable hue per extension so the same kind of file always looks the same. */
export function extensionHue(label: string) {
  return [...label].reduce((sum, c) => (sum * 31 + c.charCodeAt(0)) % 360, 17);
}

/** Combined progress of active downloads with a known size, for the sidebar button ring. */
export function overallProgress(downloads: DownloadItem[]) {
  const active = downloads.filter(d => isActive(d));
  const sized = active.filter(d => d.total > 0);
  const total = sized.reduce((sum, d) => sum + d.total, 0);
  return { active: active.length, fraction: total > 0 ? sized.reduce((sum, d) => sum + d.received, 0) / total : undefined };
}

export type FileKind = 'image' | 'video' | 'audio' | 'document' | 'archive' | 'app' | 'other';
const kinds: Record<Exclude<FileKind, 'other'>, string[]> = {
  image: ['png', 'jpg', 'jpeg', 'jfif', 'gif', 'webp', 'bmp', 'tif', 'tiff', 'heic', 'heif', 'avif', 'svg', 'ico', 'jxr', 'psd', 'raw'],
  video: ['mp4', 'm4v', 'mov', 'mkv', 'webm', 'avi', 'wmv', 'flv', 'mpg', 'mpeg', '3gp'],
  audio: ['mp3', 'wav', 'flac', 'aac', 'm4a', 'ogg', 'opus', 'wma', 'aiff', 'mid', 'midi'],
  document: ['pdf', 'doc', 'docx', 'xls', 'xlsx', 'csv', 'ppt', 'pptx', 'odt', 'ods', 'odp', 'rtf', 'txt', 'md', 'epub', 'json', 'xml', 'html', 'htm', 'pages', 'key', 'numbers'],
  archive: ['zip', 'rar', '7z', 'tar', 'gz', 'tgz', 'bz2', 'xz', 'zst', 'iso', 'cab'],
  app: ['exe', 'msi', 'msix', 'msixbundle', 'appx', 'appxbundle', 'bat', 'cmd', 'ps1', 'apk', 'dmg', 'pkg', 'deb', 'rpm', 'appimage', 'jar', 'vsix', 'crx'],
};
const kindByExtension = new Map(Object.entries(kinds).flatMap(([kind, list]) => list.map(extension => [extension, kind as FileKind])));

/** Library's filter groups, from the file name's extension. */
export function fileKind(name: string): FileKind {
  const dot = name.lastIndexOf('.');
  return (dot > 0 && kindByExtension.get(name.slice(dot + 1).toLowerCase())) || 'other';
}

/** Files Windows can show a picture of (as File Explorer's thumbnails): drawn edge to edge rather than as an icon. */
export function hasPreview(name: string) {
  const kind = fileKind(name);
  return (kind === 'image' && !/\.(svg|psd|raw)$/i.test(name)) || (kind === 'video' && !/\.(flv|mpg|mpeg|3gp)$/i.test(name)) || /\.pdf$/i.test(name);
}

/** Which picture a download's icon asks for: Windows' preview first (Library
 * tiles of finished files), then the file's own icon, then the badge alone. */
export type FilePictureStage = 'preview' | 'icon' | 'badge';
export function firstPictureStage(ready: boolean, cover = false): FilePictureStage {
  return cover && ready ? 'preview' : 'icon';
}
export function nextPictureStage(stage: FilePictureStage): FilePictureStage {
  return stage === 'preview' ? 'icon' : 'badge';
}
/** A different picture of the same row (another file, size or finished state)
 * starts over from its first stage. */
export function filePictureKey(source: 's' | 'r' | 'w', id: number, size: number, ready: boolean, cover = false) {
  return `${source}${id}:${size}:${ready}:${firstPictureStage(ready, cover)}`;
}

/** The native picture of a download (see download_icons.h): "s" = this session's id, "r" = a saved one, "w" = a Windows screenshot.
 * Asked at device pixels; |tag| changes the address once the file is finished. */
export function downloadIconUrl(source: 's' | 'r' | 'w', id: number, cssSize: number, ratio = 1, tag = '') {
  const pixels = Math.min(256, Math.max(16, Math.round(cssSize * (Number.isFinite(ratio) && ratio > 0 ? ratio : 1))));
  return `sol://ui/download-icon/${source}${Math.max(0, Math.trunc(id))}/${pixels}${/^[a-z0-9]{1,16}$/i.test(tag) ? `/${tag}` : ''}`;
}
