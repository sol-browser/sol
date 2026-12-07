import { useState, type CSSProperties } from 'react';
import { downloadIconUrl, extensionHue, extensionLabel, filePictureKey, firstPictureStage, nextPictureStage } from './downloads-model';

type Props = {
  /** "s": a download of this session (snapshot id); "r": a saved download (downloads page id); "w": a Windows screenshot. */
  source: 's' | 'r' | 'w'; id: number; name: string;
  /** Box size in CSS px; the picture is asked at device pixels. */
  size: number;
  /** The file is finished: its own icon or preview instead of its type's icon. */
  ready: boolean;
  /** Ask for Windows' preview first and draw it edge to edge (Library tiles);
   * a file without one falls back to its icon, fitted in the box. */
  cover?: boolean;
  className?: string;
};

/** A download's picture as File Explorer shows it (native, by id: the UI never
 * sees paths). The extension badge stays underneath until the picture loads,
 * and stays alone when Windows has none. */
export function FileIcon(props: Props) {
  // Another picture is another element, so its state starts fresh when it
  // mounts. Resetting it in an effect ran after paint: a picture the native
  // cache answered before that lost its load, and the row kept only the badge.
  const { source, id, size, ready, cover } = props;
  return <FilePicture key={filePictureKey(source, id, size, ready, cover)} {...props} />;
}

function FilePicture({ source, id, name, size, ready, cover, className }: Props) {
  const label = extensionLabel(name);
  const [stage, setStage] = useState(() => firstPictureStage(ready, cover));
  // The address that loaded, not a flag: a new address (another stage or
  // display scale) is not loaded until its own image says so.
  const [loadedSrc, setLoadedSrc] = useState('');
  const src = stage === 'badge' ? '' : downloadIconUrl(source, id, size, window.devicePixelRatio, stage === 'preview' ? 'pv' : ready ? 'done' : 'part');
  const shown = stage === 'badge' ? 'failed' : src === loadedSrc ? 'loaded' : 'loading';
  return <span className={`file-icon${className ? ` ${className}` : ''}`} data-cover={stage === 'preview'} data-shown={shown}
    style={{ '--file-icon-size': `${size}px`, '--file-hue': extensionHue(label) } as CSSProperties} aria-hidden="true">
    {shown !== 'loaded' && <span className="file-badge">{label}</span>}
    {src && <img key={src} src={src} alt="" draggable={false} decoding="async"
      onLoad={() => setLoadedSrc(src)} onError={() => setStage(nextPictureStage(stage))} />}
  </span>;
}
