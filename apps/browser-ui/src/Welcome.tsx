import { useEffect, useRef, useState, type ReactNode } from 'react';
import { ArrowRight, Check } from 'lucide-react';
import logoSvg from '../../../icons/sol-logo.svg?raw';
import { validTheme, type Theme } from '../../../packages/browser-contracts/src';
import { Icon } from './Icon';
import { WindowCaptionIcon } from './WindowCaptionIcon';
import { siteIcons } from './site-icons';
import { WelcomeImport } from './WelcomeImport';
import { Choice, WelcomeCard } from './WelcomeCard';
import { ThemePanel } from './Theme';
import { createSky, type Sky } from './welcome-gl';
import { useMessages } from './i18n';
import { WELCOME_TIMELINE, exitAt, welcomeAt } from './welcome-timeline';
import { BANDS, loadSpectrum, type Spectrum } from './welcome-audio';
import { welcomeSteps, type Brought, type WelcomeStep } from './welcome-model';
import './welcome.css';

// The thin logo (icons/sol-logo.svg): its viewBox frames the circle exactly.
const LOGO_PATH = /\sd="([^"]+)"/.exec(logoSvg)?.[1] ?? '';
const LOGO_VIEW = /viewBox="([^"]+)"/.exec(logoSvg)?.[1] ?? '0 0 1 1';
// Windows starts the track a moment after the welcome asks for it.
const MUSIC_LATENCY = 0.08;
// After the intro the night sky gives way to the colour field and the card, over this long.
const STEP_MOVE = 1.1;

type Step = 'intro' | WelcomeStep;
type SearchEngine = 'google' | 'duckduckgo' | 'bing' | 'brave';
type WelcomeSite = { id: string; name: string; saved: boolean };
type WelcomeState = {
  sites: WelcomeSite[]; slots: number;
  music: boolean; ready: boolean; searchEngine: SearchEngine; contentBlocker: boolean;
  theme?: Theme; spaceId?: string; defaultBrowser: { isDefault?: boolean };
};
const ENGINES: { id: SearchEngine; name: string }[] = [
  { id: 'google', name: 'Google' }, { id: 'duckduckgo', name: 'DuckDuckGo' }, { id: 'bing', name: 'Bing' }, { id: 'brave', name: 'Brave Search' },
];

/** The welcome window's own requests (windows/welcome_window.cpp). */
function welcomeQuery(command: Record<string, unknown>): Promise<string> {
  return new Promise((resolve, reject) => {
    if (!window.cefQuery) { reject(new Error('Native bridge unavailable')); return; }
    window.cefQuery({ request: JSON.stringify(command), persistent: false, onSuccess: resolve, onFailure: (_code, message) => reject(new Error(message)) });
  });
}
function parseState(raw: string): WelcomeState | null {
  try {
    const value = JSON.parse(raw);
    if (typeof value?.music !== 'boolean' || typeof value?.ready !== 'boolean' || !ENGINES.some(e => e.id === value?.searchEngine) ||
        typeof value?.contentBlocker !== 'boolean') return null;
    // The first space's theme comes once Sol's workspace is ready.
    const themed = validTheme(value.theme) && typeof value.spaceId === 'string' && value.spaceId.length > 0;
    const sites = Array.isArray(value.sites) ? value.sites.filter((site: WelcomeSite) =>
      typeof site?.id === 'string' && typeof site.name === 'string' && typeof site.saved === 'boolean') : [];
    return { sites, slots: Number.isInteger(value.slots) ? value.slots : 0, music: value.music, ready: value.ready, searchEngine: value.searchEngine, contentBlocker: value.contentBlocker,
      theme: themed ? value.theme : undefined, spaceId: themed ? value.spaceId : undefined,
      defaultBrowser: { isDefault: typeof value.defaultBrowser?.isDefault === 'boolean' ? value.defaultBrowser.isDefault : undefined } };
  } catch { return null; }
}

/**
 * Sol's first-run window, before the browser: flying through the stars, a black
 * hole forms and light bends round it, Sol's logo appears in its photon ring,
 * "meet the internet, once more."; then the setup, one card per step on a field
 * of the chosen colour (import, colour, search, ad blocking, Favorites, default browser);
 * then the browser opens. About 15 s of intro, in time with the welcome music
 * when Sol has one.
 */
export function Welcome() {
  const t = useMessages();
  const introWords = t('welcome.introWords').trim().split(/\s+/u);
  const introWordCount = introWords.length;
  const root = useRef<HTMLDivElement>(null);
  const canvas = useRef<HTMLCanvasElement>(null);
  const logo = useRef<HTMLDivElement>(null);
  const spectrum = useRef<Spectrum | null>(null);
  const words = useRef<(HTMLSpanElement | null)[]>([]);
  const button = useRef<HTMLButtonElement>(null);
  const stage = useRef<HTMLDivElement>(null);
  const clock = useRef(0);
  const stepAt = useRef<number | null>(null);   // when the intro handed over to the steps
  const leaving = useRef<number | null>(null);  // when the welcome started to close
  const [state, setState] = useState<WelcomeState | null>(null);
  const [step, setStep] = useState<Step>('intro');
  const [muted, setMuted] = useState(false);
  const [ready, setReady] = useState(false);    // the intro's arrow can be used
  const [error, setError] = useState('');
  const [picked, setPicked] = useState<string[]>([]);
  const [saving, setSaving] = useState(false);
  const [makeDefault, setMakeDefault] = useState(true);
  const [brought, setBrought] = useState<Brought>({ theme: false, favorites: false });

  useEffect(() => {
    void welcomeQuery({ method: 'welcome.state' }).then(raw => setState(parseState(raw))).catch(e => setError(String(e)));
    // Coming back from Windows Settings: has Sol become the default?
    const refresh = () => void welcomeQuery({ method: 'welcome.state' }).then(raw => setState(parseState(raw))).catch(() => undefined);
    window.addEventListener('focus', refresh);
    return () => window.removeEventListener('focus', refresh);
  }, []);
  // Sol's own startup can finish after the welcome opened: ask again until it is ready.
  useEffect(() => {
    if (!state || state.ready) return;
    const timer = window.setTimeout(() => void welcomeQuery({ method: 'welcome.state' }).then(raw => setState(parseState(raw))).catch(() => undefined), 700);
    return () => window.clearTimeout(timer);
  }, [state]);
  const music = !!state?.music;

  useEffect(() => {
    if (!state) return;
    const element = root.current!, surface = canvas.current!;
    let sky: Sky | null = createSky(surface);
    if (!sky) element.dataset.fallback = 'true';
    const resize = () => sky?.resize(element.clientWidth, element.clientHeight, Math.min(window.devicePixelRatio || 1, 2));
    const observer = new ResizeObserver(resize);
    observer.observe(element);
    resize();
    if (music) {
      void welcomeQuery({ method: 'welcome.music', action: 'play' }).catch(() => undefined);
      void loadSpectrum('/welcome-music.mp3').then(result => { spectrum.current = result; });
    }
    const heard = new Float32Array(BANDS), bands = new Float32Array(BANDS);
    let silenced = false, last = 0, frame = 0, enabled = false;
    const start = performance.now();
    const tick = (now: number) => {
      const t = (now - start) / 1000;
      clock.current = t;
      const f = welcomeAt(t, introWordCount);
      const dt = Math.min(0.05, Math.max(0, t - last));
      last = t;
      const steps = stepAt.current === null ? 0 : Math.min(1, (t - stepAt.current) / STEP_MOVE);
      const out = leaving.current === null ? null : exitAt(t - leaving.current);
      if (music && spectrum.current) spectrum.current.read(Math.max(0, t - MUSIC_LATENCY), heard);
      else heard.fill(0);
      for (let i = 0; i < BANDS; i++) bands[i] += (heard[i] - bands[i]) * (1 - Math.exp(-dt * (heard[i] > bands[i] ? 18 : 5)));
      const bass = (bands[0] + bands[1] + bands[2]) / 3;
      const size = { x: element.clientWidth / 2, y: element.clientHeight * 0.4,
        radius: Math.min(Math.max(Math.min(element.clientWidth, element.clientHeight) * 0.19, 80), 230) };
      // The sky stops drawing once the colour field covers it.
      if (steps < 1) sky?.draw({ time: t, stars: f.stars, hole: f.hole, smoke: f.smoke * (1 - 0.55 * f.outro), bass, exit: steps, ring: size });
      if (music && !silenced && t >= WELCOME_TIMELINE.music) { silenced = true; void welcomeQuery({ method: 'welcome.music', action: 'stop' }).catch(() => undefined); }
      // Sol's logo in the photon ring, its glow breathing with the bass; it widens and goes with the sky.
      const mark = logo.current!;
      const grow = 1 + steps * 0.35;
      mark.style.width = mark.style.height = `${size.radius * 2}px`;
      mark.style.left = `${size.x - size.radius}px`;
      mark.style.top = `${size.y - size.radius}px`;
      mark.style.transform = `scale(${grow})`;
      mark.style.opacity = String(f.logo * (1 - Math.min(1, steps * 1.6)));
      mark.style.setProperty('--welcome-glow', `${(6 + 16 * bass * (1 - f.outro)).toFixed(1)}px`);
      element.style.setProperty('--welcome-text-top', `${size.y + size.radius + Math.round(size.radius * 0.55) + 24}px`);
      // The intro's words and arrow make way for the steps.
      const away = Math.min(1, steps * 2.5);
      words.current.forEach((word, i) => {
        if (!word) return;
        word.style.opacity = String(f.words[i] * (1 - away));
        word.style.transform = `translateY(${(1 - f.words[i]) * 14 - away * 12}px)`;
        word.style.filter = `blur(${(1 - f.words[i]) * 10 + away * 6}px)`;
      });
      const b = button.current;
      if (b) {
        b.style.opacity = String(f.button * (1 - away));
        b.style.transform = `translateY(${(1 - f.button) * 10}px) scale(${0.92 + 0.08 * f.button})`;
        if (!enabled && f.button > 0.6 && stepAt.current === null) { enabled = true; setReady(true); b.focus({ preventScroll: true }); }
      }
      // The colour field rises like a dawn; the card follows.
      const s = stage.current;
      if (s) {
        const field = Math.max(0, Math.min(1, steps / 0.8));
        const card = Math.max(0, Math.min(1, (steps - 0.35) / 0.65));
        const ease = 1 - Math.pow(1 - card, 3);
        s.style.setProperty('--welcome-field-in', field.toFixed(3));
        s.style.setProperty('--welcome-card-in', ease.toFixed(3));
      }
      element.style.opacity = String(out?.opacity ?? 1);
      if (out?.done) { void welcomeQuery({ method: 'welcome.finish' }).catch(() => undefined); return; }
      frame = requestAnimationFrame(tick);
    };
    frame = requestAnimationFrame(tick);
    return () => { cancelAnimationFrame(frame); observer.disconnect(); sky?.dispose(); sky = null; };
  }, [state !== null, music, introWordCount]);  // eslint-disable-line react-hooks/exhaustive-deps

  const toSteps = () => {
    if (stepAt.current !== null) return;
    stepAt.current = clock.current;
    setReady(false);
    setStep('import');
  };
  const finish = () => {
    if (leaving.current !== null) return;
    leaving.current = clock.current;
    if (music) void welcomeQuery({ method: 'welcome.music', action: 'stop' }).catch(() => undefined);
  };
  const toggleMusic = () => {
    void welcomeQuery({ method: 'welcome.music', action: muted ? 'unmute' : 'mute' }).catch(() => undefined);
    setMuted(!muted);
  };
  const ask = (command: Record<string, unknown>) =>
    void welcomeQuery(command).then(raw => { setError(''); setState(parseState(raw)); }).catch(e => setError(e instanceof Error ? e.message : String(e)));
  const go = (next: WelcomeStep | 'finish') => { setError(''); if (next === 'finish') finish(); else setStep(next); };
  const steps = welcomeSteps(brought);
  const neighbour = (offset: number) => steps[steps.indexOf(step as WelcomeStep) + offset];
  const index = steps.indexOf(step as WelcomeStep) + 1, total = steps.length;
  const back = index > 1 ? () => go(neighbour(-1)) : undefined;
  const forward = () => go(neighbour(1) ?? 'finish');

  // The colour step edits the first space's theme with Sol's own editor; the
  // field behind the card is that theme's real background (welcome.css).
  const starting = !state?.ready || !state.theme;

  useEffect(() => {
    if (step === 'favorites') void welcomeQuery({ method: 'welcome.state' })
      .then(raw => setState(parseState(raw))).catch(e => setError(String(e)));
  }, [step]);

  let card: ReactNode = null;
  if (step === 'import') card = <WelcomeImport query={welcomeQuery} ready={!!state?.ready} index={index} total={total} onDone={forward}
    onImported={result => {
      setBrought(now => ({ theme: now.theme || result.theme, favorites: now.favorites || result.favorites }));
      // Sol now stands on the imported Space: the field takes its colours.
      void welcomeQuery({ method: 'welcome.state' }).then(raw => setState(parseState(raw))).catch(() => undefined);
    }} />;
  else if (step === 'theme') card = <WelcomeCard index={index} total={total} title={t('welcome.theme.title')} detail={t('welcome.theme.detail')} back={back} next={forward} wide>
    {state?.theme && state.spaceId ? <ThemePanel theme={state.theme} spaceId={state.spaceId} label={t('welcome.theme.title')}
      command={async request => { const raw = await welcomeQuery(request as Record<string, unknown>); setState(parseState(raw) ?? state); }} /> : null}
    {starting && <p className="welcome-note">{t('welcome.starting')}</p>}
  </WelcomeCard>;
  else if (step === 'search') card = <WelcomeCard index={index} total={total} title={t('welcome.search.title')} detail={t('welcome.searchDetail')} back={back} next={forward}>
    <div className="welcome-options" role="radiogroup" aria-label={t('settings.site.engine')}>
      {ENGINES.map(engine => <Choice key={engine.id} name={engine.id} checked={state?.searchEngine === engine.id}
        onSelect={() => ask({ method: 'welcome.searchEngine', value: engine.id })}><strong>{engine.name}</strong></Choice>)}
    </div>
  </WelcomeCard>;
  else if (step === 'blocker') card = <WelcomeCard index={index} total={total} title={t('welcome.blocker.title')} detail={t('welcome.blocker.detail')} back={back} next={forward}>
    <div className="welcome-options welcome-options-wide" role="radiogroup" aria-label={t('settings.blocker.title')}>
      <Choice name="yes" checked={!!state?.contentBlocker} onSelect={() => ask({ method: 'welcome.contentBlocker', value: true })}>
        <strong>{t('welcome.yes')}</strong>{t('welcome.blocker.yes')}</Choice>
      <Choice name="no" checked={state?.contentBlocker === false} onSelect={() => ask({ method: 'welcome.contentBlocker', value: false })}>
        <strong>{t('welcome.no')}</strong>{t('welcome.blocker.no')}</Choice>
    </div>
  </WelcomeCard>;
  else if (step === 'favorites') {
    const slots = state?.slots ?? 0;
    card = <WelcomeCard index={index} total={total} title={t('welcome.favorites.title')}
      detail={t(slots ? 'welcome.favorites.detail' : 'welcome.favorites.full')} back={back} next={forward}
      nextLabel={picked.length ? undefined : t('welcome.favorites.skip')}>
      <div className="welcome-sites" role="group" aria-label={t('welcome.favorites.title')}>
        {state?.sites.map(site => {
          const selected = site.saved || picked.includes(site.id);
          return <button type="button" key={site.id} data-name={site.id} className="welcome-option"
            role="checkbox" aria-checked={selected} disabled={site.saved || (!selected && picked.length >= slots)}
            onClick={() => setPicked(current => selected ? current.filter(id => id !== site.id) : [...current, site.id])}>
            <img src={siteIcons.get(site.id)} width="34" height="34" alt="" draggable={false} />
            {site.name}
            {selected && <Check size={15} strokeWidth={3} aria-hidden="true" />}
          </button>;
        })}
      </div>
    </WelcomeCard>;
  }
  else if (step === 'default') {
    const already = !!state?.defaultBrowser.isDefault;
    card = <WelcomeCard index={index} total={total} title={t('welcome.default.title')} detail={t('welcome.default.detail')} back={back}
      busy={saving} nextLabel={t('welcome.start')} next={async () => {
        if (picked.length) {
          setSaving(true);
          try { await welcomeQuery({ method: 'welcome.favorites', sites: picked }); }
          catch (e) { setSaving(false); setError(e instanceof Error ? e.message : String(e)); return; }
        }
        // Windows' own Default Apps page confirms the choice; the browser opens meanwhile.
        if (makeDefault && !already) void welcomeQuery({ method: 'welcome.makeDefault' }).catch(() => undefined);
        go('finish');
      }}>
      {already ? <p className="welcome-done"><Check size={18} strokeWidth={2.4} aria-hidden="true" />{t('settings.default.active')}</p> :
        <div className="welcome-options welcome-options-wide" role="radiogroup" aria-label={t('settings.default.title')}>
          <Choice name="yes" checked={makeDefault} onSelect={() => setMakeDefault(true)}><strong>{t('welcome.yes')}</strong>{t('welcome.default.yes')}</Choice>
          <Choice name="no" checked={!makeDefault} onSelect={() => setMakeDefault(false)}><strong>{t('welcome.no')}</strong>{t('welcome.default.no')}</Choice>
        </div>}
      {!already && makeDefault && <p className="welcome-note">{t('welcome.default.windows')}</p>}
    </WelcomeCard>;
  }

  return <div ref={root} className="welcome" data-step={step} aria-label={t('welcome.title')}>
    <canvas ref={canvas} className="welcome-sky" aria-hidden="true" tabIndex={-1} />
    {step !== 'intro' && <div ref={stage} className="welcome-stage">
      <div className="welcome-field" aria-hidden="true" />
      <div className="welcome-card-slot" key={step}>{card}</div>
      {error && <p className="welcome-error" role="alert">{error}</p>}
    </div>}
    <div className="welcome-drag" aria-hidden="true" />
    <span className="welcome-caption">
      <button className="caption-button" type="button" aria-label={t('toolbar.minimize')} onClick={() => void welcomeQuery({ method: 'welcome.window', action: 'minimize' })}><WindowCaptionIcon name="minimize" /></button>
      <button className="caption-button window-close" type="button" aria-label={t('welcome.close')} onClick={() => void welcomeQuery({ method: 'welcome.window', action: 'close' })}><WindowCaptionIcon name="close" /></button>
    </span>
    <div ref={logo} className="welcome-logo" aria-hidden="true">
      <svg viewBox={LOGO_VIEW}><path d={LOGO_PATH} fillRule="evenodd" /></svg>
    </div>
    {step === 'intro' && <>
      <h1 className="welcome-title">
        {introWords.map((word, i) => <span key={i} ref={element => { words.current[i] = element; }} className="welcome-word">{word}</span>)}
      </h1>
      <button ref={button} type="button" className="welcome-go" aria-label={t('welcome.continue')} title={t('welcome.continue')} disabled={!ready} onClick={toSteps}>
        <ArrowRight size={22} strokeWidth={2} aria-hidden="true" /></button>
    </>}
    {music && <button type="button" className="welcome-sound" aria-label={muted ? t('welcome.unmute') : t('welcome.mute')} title={muted ? t('welcome.musicOn') : t('welcome.musicOff')}
      aria-pressed={!muted} onClick={toggleMusic}><Icon name={muted ? 'muted' : 'speaker'} /></button>}
  </div>;
}
