import type { TreeNode } from '../../../packages/browser-contracts/src';
import { fileIconKind, type FileIconKind } from './file-icon-model';
import { googleEditor, type GoogleEditor } from './google-editor-icon';
import { displayedAddress } from './site-icon-model';
import { siteFavicon } from './site-icons';
import { Icon } from './Icon';
import { isEaselUrl } from './internal-pages';

const artwork = {
  pdf: { color: '#bd3456', glyph: 'M6.2 15V9.5h2a1.4 1.4 0 0 1 0 2.8h-2 M11.4 11.5h1.8 M11.4 14h1.8' },
  html: { color: '#a84d25', glyph: 'm7.7 9.8-2 2.2 2 2.2 m3.6-4.4 2 2.2-2 2.2' },
  svg: { color: '#7751b2', glyph: 'M6.2 14.5c.4-3.4 2.1-5 6.5-5 M6.2 13.8v1.4 M5.5 14.5h1.4 M12.7 8.8v1.4 M12 9.5h1.4' },
  image: { color: '#326a9e', glyph: 'm5.8 14.5 2.7-3.3 1.9 2 1.2-1.3 1.7 2 M12.2 9.4h.1' },
  video: { color: '#7c479c', glyph: 'M7.6 9.2v5.6l4.8-2.8z' },
  audio: { color: '#167b7b', glyph: 'M8.6 13.9V9.4l3.9-1.1v1.8l-3.9 1.1 M8.6 14a1.3.9 0 1 1-2.6 0 1.3.9 0 1 1 2.6 0' },
  text: { color: '#53647d', glyph: 'M6 9.8h7 M6 12.4h5.5 M6 15h7' },
  table: { color: '#28774f', glyph: 'M6 9.5h7v5.7H6z M6 12.35h7 m-3.5-2.85v5.7' },
  data: { color: '#8d5a16', glyph: 'M8 9c-1.8 0-1.1 1.5-1.4 2.3l-.9.7.9.7c.3.8-.4 2.3 1.4 2.3 M11 9c1.8 0 1.1 1.5 1.4 2.3l.9.7-.9.7c-.3.8.4 2.3-1.4 2.3' },
  code: { color: '#355b9d', glyph: 'm7.2 10-1.5 2 1.5 2 m4.6-4 1.5 2-1.5 2 M10.3 9.3l-1.6 5.4' },
  file: { color: '#697184', glyph: 'M6.3 12.4h6.3' },
} satisfies Record<FileIconKind, { color: string; glyph: string }>;

const editorArtwork = {
  document: { color: '#2865ca', glyph: artwork.text.glyph },
  spreadsheets: { color: '#168455', glyph: artwork.table.glyph },
  forms: { color: '#7651b4', glyph: 'M6 10h1m3 0h3M6 12.5h1m3 0h3M6 15h1m3 0h3' },
  presentation: { color: '#a86b13', glyph: 'M6 10h7v5H6z' },
  drawings: { color: '#ba4737', glyph: 'M6 14.5l2-4 2 4H6zm7 0a1.5 1.5 0 1 0 0-3 1.5 1.5 0 0 0 0 3z' },
} satisfies Record<GoogleEditor, { color: string; glyph: string }>;

function DocumentMark({ color, glyph, file }: { color: string; glyph: string; file?: FileIconKind }) {
  return <svg className="site-mark" viewBox="0 0 20 20" width="18" height="18" data-file-icon={file}
    aria-hidden="true" focusable="false">
    <path fill={color} d="M5 1.5h6.5L16 6v10.5a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-13a2 2 0 0 1 2-2Z" />
    <path fill="white" opacity=".42" d="M11.5 1.5V5a1 1 0 0 0 1 1H16Z" />
    <path d={glyph} fill="none" stroke="white" strokeWidth="1.25" strokeLinecap="round" strokeLinejoin="round" />
  </svg>;
}

export function GoogleEditorMark({ editor }: { editor: GoogleEditor }) {
  return <DocumentMark {...editorArtwork[editor]} />;
}

export function SiteMark({ node }: { node: Pick<TreeNode, 'url' | 'currentUrl' | 'live' | 'favicon'> }) {
  const kind = fileIconKind(node);
  if (kind) return <DocumentMark {...artwork[kind]} file={kind} />;
  if (isEaselUrl(displayedAddress(node))) return <Icon name="easel" className="site-mark fallback-site-icon" />;
  const favicon = siteFavicon(node);
  if (favicon) return <img className="site-mark favicon" src={favicon} alt="" draggable={false} />;
  const editor = googleEditor(displayedAddress(node));
  if (editor) return <GoogleEditorMark editor={editor} />;
  return <Icon name="globe" className="site-mark fallback-site-icon" />;
}
