import type { TreeNode } from '../../../packages/browser-contracts/src';

export type FileIconKind = 'pdf' | 'html' | 'svg' | 'image' | 'video' | 'audio' | 'text' | 'table' | 'data' | 'code' | 'file';

const formats = {
  pdf: 'pdf',
  html: 'htm html shtml xht xhtml mht mhtml',
  svg: 'svg svgz',
  image: 'avif bmp gif ico jpeg jpg png webp apng jfif',
  video: 'm4v mov mp4 ogv webm',
  audio: 'aac flac m4a mp3 oga ogg opus wav',
  text: 'log md markdown rst text txt',
  table: 'csv tsv',
  data: 'geojson json jsonl ndjson xml rss atom yaml yml',
  code: 'css cjs js jsx mjs sql ts tsx',
} satisfies Record<Exclude<FileIconKind, 'file'>, string>;

const byExtension = new Map(Object.entries(formats).flatMap(([kind, extensions]) =>
  extensions.split(' ').map(extension => [extension, kind as FileIconKind] as const)));

/** Classify a local Windows file by the last component of its display URL. */
export function fileIconKind(tab: Pick<TreeNode, 'url' | 'currentUrl' | 'live'>): FileIconKind | undefined {
  const address = tab.live && tab.currentUrl && tab.currentUrl !== 'about:blank' ? tab.currentUrl : tab.url;
  if (!/^file:\/\/\//iu.test(address)) return undefined;
  let path: string;
  try { path = new URL(address).pathname; } catch { return undefined; }
  if (!/^\/[a-z]:\//iu.test(path)) return undefined;
  let name = path.slice(path.lastIndexOf('/') + 1);
  if (!name) return undefined;
  try { name = decodeURIComponent(name); } catch { /* A malformed escape is display data. */ }
  const dot = name.lastIndexOf('.');
  return (dot > 0 ? byExtension.get(name.slice(dot + 1).toLowerCase()) : undefined) ?? 'file';
}

