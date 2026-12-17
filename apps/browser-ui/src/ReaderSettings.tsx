import { useEffect, useState } from 'react';
import { useMessages } from './i18n';
import { Icon } from './Icon';
import { READER_FONTS, READER_SIZE, READER_SPACINGS, READER_THEMES, READER_WIDTHS, type ReaderSettings } from './site-model';

/** Reader settings, opened from the gear on a reader page (reader/reader_mode.cpp). Every change
 *  shows on the open reader page at once; native code applies it, then saves it for all reader pages. */
export function ReaderSettingsPanel({ settings, command }: { settings: ReaderSettings; command: (request: object) => void }) {
  const t = useMessages();
  const [reading, setReading] = useState(settings);
  useEffect(() => setReading(settings), [settings]);
  const change = (patch: Partial<ReaderSettings>) => {
    const next = { ...reading, ...patch };
    setReading(next);
    command({ method: 'reader.settings', settings: next });
  };
  return <section className="popover site-popover reader-settings" aria-label={t('site.reading')}>
    <h2 className="reader-settings-title">{t('site.reading')}</h2>
    <div className="site-reading-themes" role="group" aria-label={t('site.readingTheme')}>
      {READER_THEMES.map(theme => <button key={theme} type="button" className="site-reading-theme" data-theme={theme}
        aria-pressed={reading.theme === theme} aria-label={t(`site.readingTheme.${theme}`)} title={t(`site.readingTheme.${theme}`)}
        onClick={() => change({ theme })}>Aa</button>)}
    </div>
    {/* Icon rows with full-width choices: long labels (Ukrainian) never push the popover wider. */}
    <div className="site-reading-row" title={t('site.readingFont')}><Icon name="readerFont" />
      <span className="segmented" role="group" aria-label={t('site.readingFont')}>{READER_FONTS.map(font =>
        <button key={font} type="button" data-font={font} aria-pressed={reading.font === font}
          onClick={() => change({ font })}>{t(`site.readingFont.${font}`)}</button>)}</span></div>
    <div className="site-reading-row" title={t('site.readingSize')}><Icon name="readerSize" />
      <span className="segmented" role="group" aria-label={t('site.readingSize')}>
        <button type="button" aria-label={t('site.readingSmaller')} title={t('site.readingSmaller')} disabled={reading.size <= READER_SIZE.min}
          onClick={() => change({ size: Math.max(READER_SIZE.min, reading.size - READER_SIZE.step) })}>A−</button>
        <span className="site-reading-size" aria-live="polite">{reading.size}</span>
        <button type="button" aria-label={t('site.readingLarger')} title={t('site.readingLarger')} disabled={reading.size >= READER_SIZE.max}
          onClick={() => change({ size: Math.min(READER_SIZE.max, reading.size + READER_SIZE.step) })}>A+</button>
      </span></div>
    <div className="site-reading-row" title={t('site.readingWidth')}><Icon name="readerWidth" />
      <span className="segmented" role="group" aria-label={t('site.readingWidth')}>{READER_WIDTHS.map(width =>
        <button key={width} type="button" aria-pressed={reading.width === width}
          onClick={() => change({ width })}>{t(`site.readingWidth.${width}`)}</button>)}</span></div>
    <div className="site-reading-row" title={t('site.readingSpacing')}><Icon name="readerSpacing" />
      <span className="segmented" role="group" aria-label={t('site.readingSpacing')}>{READER_SPACINGS.map(spacing =>
        <button key={spacing} type="button" aria-pressed={reading.spacing === spacing}
          onClick={() => change({ spacing })}>{t(`site.readingSpacing.${spacing}`)}</button>)}</span></div>
  </section>;
}
