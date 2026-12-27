import { useEffect, useId, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import { RotateCcw } from 'lucide-react';
import { useMessages } from './i18n';
import { markMatches } from './settings-search';
import { useSettings } from './settings-context';

// The rows and controls every Settings page is made of.

/** Text with the letters the person searched for marked. */
export function Marked({ text }: { text: string }) {
  const { term } = useSettings();
  let at = 0;
  return <>{markMatches(text, term).map(piece => {
    const key = at; at += piece.text.length;
    return piece.match ? <mark key={key}>{piece.text}</mark> : piece.text;
  })}</>;
}

export function SettingGroup({ title, id, children }: { title?: string; id?: string; children: ReactNode }) {
  const own = useId(), heading = id ?? own;
  return <section className="setting-section" aria-labelledby={title ? heading : undefined}>
    {title && <h2 id={heading}>{title}</h2>}
    <div className="setting-group">{children}</div>
  </section>;
}

type RowProps = {
  id?: string; title: string; detail?: ReactNode;
  /** The control takes the row's whole width, under the text. */
  wide?: boolean;
  /** Shown, but it cannot be used now (|detail| says why). */
  unavailable?: boolean;
  /** Set when the value is not the standard one: puts it back. */
  reset?: () => void;
  children?: ReactNode;
};
/** Name and one line of help on the left, the control on the right. */
export function SettingRow({ id, title, detail, wide = false, unavailable = false, reset, children }: RowProps) {
  const t = useMessages();
  const { picked, flash, errors } = useSettings();
  const error = id ? errors[id] : undefined;
  return <div className="setting-row" data-setting={id} data-wide={wide || undefined} data-unavailable={unavailable || undefined}
    data-picked={(!!id && picked === id) || undefined} data-flash={(!!id && flash === id) || undefined}>
    <div className="setting-text">
      <div className="setting-name"><span><Marked text={title} /></span>
        {reset && !unavailable && <button type="button" className="setting-reset" title={t('settings.reset.one')}
          aria-label={t('settings.reset.named', { setting: title })} onClick={reset}><RotateCcw size={12} /></button>}</div>
      {detail && <div className="setting-detail">{detail}</div>}
      {error && <p className="setting-error" role="alert">{error}</p>}
    </div>
    {children && <div className="setting-control">{children}</div>}
  </div>;
}

export function Switch({ label, checked, disabled = false, onChange }: { label: string; checked: boolean; disabled?: boolean; onChange: (checked: boolean) => void }) {
  return <button type="button" className="settings-switch" role="switch" aria-label={label} aria-checked={checked} disabled={disabled}
    onClick={() => onChange(!checked)}><span /></button>;
}

/** A row with a switch that is not one of the catalogue's settings (a filter list, for example). */
export function SettingsToggle({ id, title, description, checked, disabled, onChange }: {
  id?: string; title: string; description?: string; checked: boolean; disabled: boolean; onChange: () => void }) {
  return <SettingRow id={id} title={title} detail={description}><Switch label={title} checked={checked} disabled={disabled} onChange={onChange} /></SettingRow>;
}

export type Option<T extends string> = { value: T; label: string; disabled?: boolean };
type ChoiceProps<T extends string> = { id?: string; label: string; value: T; options: readonly Option<T>[]; disabled?: boolean; onChange: (value: T) => void };

/** Two to four short choices side by side. */
export function Segments<T extends string>({ id, name, label, value, options, disabled = false, onChange }: ChoiceProps<T> & { name?: string }) {
  const own = useId();
  return <div className="setting-segments" id={id} role="radiogroup" aria-label={label}>
    {options.map(option => <label key={option.value}>
      <input type="radio" name={name ?? own} value={option.value} checked={value === option.value} disabled={disabled || option.disabled}
        onChange={() => onChange(option.value)} />{option.label}</label>)}
  </div>;
}

export function Select<T extends string>({ id, label, value, options, disabled = false, onChange }: ChoiceProps<T>) {
  return <select id={id} aria-label={label} value={value} disabled={disabled} onChange={event => onChange(event.target.value as T)}>
    {options.map(option => <option key={option.value} value={option.value} disabled={option.disabled}>{option.label}</option>)}
  </select>;
}

type SliderProps = {
  id?: string; label: string; value: number; min: number; max: number; step?: number; standard: number;
  text: (value: number) => string; disabled?: boolean;
  /** Changes apply while the thumb moves; otherwise when it is let go. */
  live?: boolean;
  /** Named stops: a dot and a label each (then |min| is 0 and |max| the last one). */
  stops?: readonly string[];
  look?: 'transparency';
  onChange: (value: number) => void;
};
/** The one slider: filled up to the thumb, a notch at the standard value (a double click returns
 *  to it), the value in a bubble while it is moved. A real range input is underneath. */
export function Slider({ id, label, value, min, max, step = 1, standard, text, disabled = false, live = false, stops, look, onChange }: SliderProps) {
  const input = useRef<HTMLInputElement>(null);
  const [moving, setMoving] = useState<number>();
  const shown = moving ?? value;
  const settled = useRef(onChange);
  useEffect(() => { settled.current = next => { if (!live) onChange(next); }; });
  useEffect(() => {
    // The browser's own "change": the thumb was let go, or a key moved it (React's onChange is every move).
    const element = input.current;
    if (!element) return;
    const settle = () => { setMoving(undefined); settled.current(element.valueAsNumber); };
    element.addEventListener('change', settle);
    return () => element.removeEventListener('change', settle);
  }, []);
  const place = (at: number) => (at - min) / (max - min);
  const pick = (next: number) => { setMoving(undefined); if (next !== value) onChange(next); };
  return <div className="setting-slider-box">
    <div className="setting-slider" data-look={look} data-disabled={disabled || undefined} style={{ '--at': place(shown), '--standard': place(standard) } as CSSProperties}>
      <div className="setting-slider-track">
        {stops?.map((stop, index) => <i key={stop} style={{ left: `${index / (stops.length - 1) * 100}%` }} />)}
        <span className="setting-slider-standard" /></div>
      <span className="setting-slider-thumb" /><span className="setting-slider-value" aria-hidden="true">{text(shown)}</span>
      <input ref={input} id={id} type="range" min={min} max={max} step={step} value={shown} disabled={disabled} aria-label={label} aria-valuetext={text(shown)}
        onChange={event => { const next = event.currentTarget.valueAsNumber; setMoving(next); if (live) onChange(next); }}
        onDoubleClick={() => pick(standard)} />
    </div>
    {stops ? <div className="setting-slider-stops" aria-hidden="true">{stops.map((stop, index) =>
      <button key={stop} type="button" tabIndex={-1} disabled={disabled} data-current={index === shown || undefined}
        style={{ left: `${index / (stops.length - 1) * 100}%` }} onClick={() => pick(index)}>{stop}</button>)}</div>
      : <output className="setting-slider-text">{text(shown)}</output>}
  </div>;
}
