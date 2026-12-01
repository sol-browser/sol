import { useEffect, useRef, type ReactNode } from 'react';
import { ArrowLeft, ArrowRight } from 'lucide-react';
import { useMessages } from './i18n';
import { stepCount } from './welcome-model';

/** One of the card's choices: a radio row ("**Yes**, block them"), optionally with a picture on the right. */
export function Choice({ checked, disabled, onSelect, children, aside, name }: {
  checked: boolean; disabled?: boolean; onSelect: () => void; children: ReactNode; aside?: ReactNode; name?: string;
}) {
  return <button type="button" role="radio" aria-checked={checked} className="welcome-option" data-aside={!!aside} disabled={disabled}
    data-name={name} onClick={onSelect}>
    <span className="welcome-radio" aria-hidden="true" />
    <span className="welcome-option-text">{children}</span>
    {aside && <span className="welcome-option-aside" aria-hidden="true">{aside}</span>}
  </button>;
}

type CardProps = {
  index: number; title: string; detail: string; children: ReactNode;
  back?: () => void; next: () => void; nextLabel?: string; nextDisabled?: boolean;
  later?: { label: string; run: () => void }; busy?: boolean;
  /** A larger card for a choice that needs room (the theme editor). */
  wide?: boolean;
};
/**
 * One step of the setup: on the left its number, title, a line about it and
 * the buttons; on the right the choice itself.
 */
export function WelcomeCard({ index, title, detail, children, back, next, nextLabel, nextDisabled, later, busy, wide }: CardProps) {
  const t = useMessages();
  const pad = (n: number) => String(n).padStart(2, '0');
  const primary = useRef<HTMLButtonElement>(null);
  useEffect(() => { if (!nextDisabled) primary.current?.focus({ preventScroll: true }); }, [index, nextDisabled]);
  return <section className="welcome-card" data-wide={!!wide} aria-labelledby="welcome-card-title" aria-busy={busy || undefined}>
    <div className="welcome-card-text">
      <p className="welcome-count">{t('welcome.count', { step: pad(index), total: pad(stepCount()) })}</p>
      <h2 id="welcome-card-title">{title}</h2>
      <p className="welcome-lead">{detail}</p>
      <div className="welcome-nav">
        <button type="button" className="welcome-back" aria-label={t('toolbar.back')} title={t('toolbar.back')} disabled={!back || busy} onClick={back}>
          <ArrowLeft size={17} strokeWidth={2} aria-hidden="true" /></button>
        <button ref={primary} type="button" className="welcome-primary" disabled={nextDisabled || busy} onClick={next}>
          {nextLabel ?? t('welcome.next')}<ArrowRight size={17} strokeWidth={2} aria-hidden="true" /></button>
        {later && <button type="button" className="welcome-later" disabled={busy} onClick={later.run}>{later.label}</button>}
      </div>
    </div>
    <div className="welcome-card-side">{children}</div>
  </section>;
}

