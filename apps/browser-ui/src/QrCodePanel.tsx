import { useMemo, useState } from 'react';
import { Icon } from './Icon';
import { useMessages } from './i18n';
import { onlyThisComputer, qrCode, qrDigits, qrPath } from './qr-code';

const QUIET = 4;  // Modules of white a scanner needs around the code.

/** The page menu's QR code of the page or a picture. */
export function QrCodePanel({ url, command }: { url: string; command: (request: object) => Promise<void> }) {
  const t = useMessages();
  const [failed, setFailed] = useState(false);
  const code = useMemo(() => qrCode(url), [url]);
  const side = (code?.length ?? 0) + QUIET * 2;
  const shown = url.replace(/^https?:\/\/(?:www\.)?/, '').replace(/\/$/, '');
  const picture = (action: 'copy' | 'save') => {
    if (code) command({ method: 'qr.picture', action, size: code.length, modules: qrDigits(code) }).catch(() => setFailed(true));
  };
  return <section className="popover qr-popover" aria-labelledby="qr-title">
    <header>
      <h2 id="qr-title">{t('qr.title')}</h2>
      <button type="button" className="popover-text-button" aria-label={t('qr.close')}
        onClick={() => void command({ method: 'panel.close' }).catch(() => undefined)}><Icon name="close" /></button>
    </header>
    {code ? <>
      <svg className="qr-code" role="img" aria-label={t('qr.label', { address: shown })} viewBox={`${-QUIET} ${-QUIET} ${side} ${side}`} shapeRendering="crispEdges">
        <path d={qrPath(code)} />
      </svg>
      <p className="qr-address" dir="ltr" title={url}>{shown}</p>
      {onlyThisComputer(url) && <p className="qr-note">{t('qr.local')}</p>}
      <div className="qr-actions">
        <button type="button" className="popover-action-button" data-action="qr-copy" onClick={() => picture('copy')}><Icon name="copy" />{t('qr.copy')}</button>
        <button type="button" className="popover-action-button" data-action="qr-save" onClick={() => picture('save')}><Icon name="download" />{t('qr.save')}</button>
      </div>
      {failed && <p className="popover-error" role="alert">{t('qr.error')}</p>}
    </> : <p className="qr-note" role="status">{t('qr.tooLong')}</p>}
  </section>;
}
