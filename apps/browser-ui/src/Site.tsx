import { useEffect, useRef, useState, type CSSProperties } from 'react';
import { Pencil } from 'lucide-react';
import { useMessages } from './i18n';
import { Icon, type IconName } from './Icon';
import { PERMISSIONS, VOLUME, defaultValue, isCustomized, isSecure, siteHost, type PermissionKey, type SiteExtension, type SiteInfo, type SiteValue, type SiteBlocker } from './site-model';

const ICONS: Record<PermissionKey, IconName> = {
  camera: 'camera', microphone: 'mic', location: 'location', notifications: 'bell', clipboard: 'clipboard', popups: 'popup',
};
type View = 'main' | 'permissions';

/** Arc-style site popover: share, extensions, then connection and permissions behind "Secure". */
export function SitePanel({ site, extensions, details, changed, set, reset, reload, autoPip, developer, volume, command, blocker, setBlocker, extensionsAvailable }: { site: SiteInfo; extensions: SiteExtension[]; details: number;
    blocker?: SiteBlocker; setBlocker: (enabled: boolean) => void; extensionsAvailable: boolean;
    changed: boolean; set: (key: PermissionKey, value: SiteValue) => void; reset: () => void; reload: () => void; autoPip: (value: boolean) => Promise<unknown>;
    developer: (value: boolean) => Promise<unknown>;
    /** The site's volume: heard at once while |save| is false, saved for the site when true. */
    volume: (value: number, save: boolean) => Promise<unknown>;
    command: (request: object) => void }) {
  const t = useMessages();
  const [view, setView] = useState<View>('main');
  // The switch moves on click; the saved value published by Red confirms it,
  // and a failed save puts it back.
  const [pip, setPip] = useState(site.autoPip);
  useEffect(() => setPip(site.autoPip), [site.autoPip]);
  const [dev, setDev] = useState(site.developer);
  useEffect(() => setDev(site.developer), [site.developer]);
  // The slider follows the hand; the value published by Sol confirms it once saved.
  const [level, setLevel] = useState(site.volume);
  useEffect(() => setLevel(site.volume), [site.volume]);
  const saveLevel = (value: number) => { setLevel(value); volume(value, true).catch(() => setLevel(site.volume)); };
  // "All Site Settings" in the native "…" menu opens the permissions view.
  const seen = useRef(details);
  useEffect(() => { if (details !== seen.current) { seen.current = details; setView('permissions'); } }, [details]);
  const host = siteHost(site.origin);
  const secure = isSecure(site.origin);
  const live = site.media.camera ? t(site.media.microphone ? 'site.cameraMicrophone' : 'site.camera') : site.media.microphone ? t('site.microphone') : '';
  const liveNotice = live && <p className="site-live" role="status"><span className="live-dot" />{live}</p>;
  if (view === 'permissions') return <section className="popover site-popover" aria-label={t('toolbar.siteSettings')}>
    <header>
      <button type="button" className="site-back" aria-label={t('toolbar.back')} onClick={() => setView('main')}><Icon name="chevron" /></button>
      <span className="site-identity" data-secure={secure}><Icon name={secure ? 'lock' : 'globe'} /></span>
      <span className="site-heading"><h2>{host || t('site.thisPage')}</h2>
        <span>{!site.origin ? t('site.browserPage') : secure ? t('site.secureDetail') : t('site.insecureDetail')}</span></span>
    </header>
    {liveNotice}
    {site.origin ? <ul>{site.permissions.map(({ key, value }) => {
      const { values } = PERMISSIONS[key];
      const label = t(`site.permission.${key}`);
      return <li key={key} className="site-row" data-permission={key}>
        <Icon name={ICONS[key]} /><span className="site-label">{label}</span>
        <span className="segmented" role="group" aria-label={label}>{values.map(option =>
          <button key={option} type="button" aria-label={t('site.permissionAction', { permission: label, action: t(`site.value.${option}`) })} aria-pressed={value === option}
            data-value={option} onClick={() => value !== option && set(key, option)}>{t(`site.value.${option}`)}</button>)}</span>
      </li>;
    })}</ul> : <p className="popover-empty"><Icon name="globe" />{t('site.onlySites')}</p>}
    {site.origin && <footer className="site-footer">
      <button type="button" className="popover-text-button" data-action="reset" disabled={!isCustomized(site)} onClick={reset}>{t('site.reset')}</button>
      {changed && <button type="button" className="popover-text-button site-reload" onClick={reload}><Icon name="reload" />{t('site.reload')}</button>}
    </footer>}
  </section>;
  // Arc shows a switch for each permission this site already has a decision for.
  const decided = site.permissions.filter(p => p.value !== 'ask' && p.value !== defaultValue(p.key));
  return <section className="popover site-popover site-main" aria-label={t('site.controls')}>
    {/* One row of icon buttons: share, capture, reader, developer mode (a toggle), Boost. */}
    <div className="site-actions">
      <button type="button" className="site-share site-capture" aria-label={t('site.share')} title={t('site.share')} disabled={!site.origin}
        onClick={() => command({ method: 'site.share' })}><Icon name="share" /></button>
      {/* Capture: hover an element or drag an area; the overlay also saves the full page or the visible part (windows/page_capture.cpp). */}
      <button type="button" className="site-share site-capture" aria-label={t('site.capture')} title={t('site.capture')} disabled={!site.origin}
        onClick={() => command({ method: 'site.capture' })}><Icon name="shot" /></button>
      {/* Reader mode: the article as plain text, or back to the page (reader/reader_mode.cpp). */}
      <button type="button" className="site-share site-capture site-reader" aria-pressed={!!site.reader}
        aria-label={t(site.reader ? 'site.readerExit' : 'site.reader')} title={t(site.reader ? 'site.readerExit' : 'site.reader')}
        disabled={!site.origin && !site.reader} onClick={() => command({ method: 'site.reader' })}><Icon name="fileText" /></button>
      {/* Developer mode for this site (windows/developer_mode.h): local sites start on, others off. */}
      {site.origin && site.developer !== undefined && <button type="button" className="site-share site-capture site-toggle" aria-pressed={dev ?? false}
        aria-label={t('site.developer')} title={t('site.developer')}
        onClick={() => { const value = !(dev ?? false); setDev(value); developer(value).catch(() => setDev(site.developer)); }}><Icon name="code" /></button>}
      {/* Boost: a new Boost for this site, edited in its own window (windows/boost_window.cpp), as Zen's Boost
          button does; a dot while one of the site's Boosts is on. */}
      {site.boost && <button type="button" className="site-share site-capture site-boost-open" data-on={site.boost.boosts.some(item => item.active)}
        aria-label={t('site.boostCreate')} title={t('site.boostCreate')}
        onClick={() => command({ method: 'site.boostEditor' })}><Icon name="brush" /></button>}
    </div>
    {/* This site's Boosts (Zen's site panel): a row turns its Boost on, the others off, or off again; the
        pencil opens it in the editor. */}
    {site.boost && site.boost.boosts.length > 0 && !site.reader && <div className="site-group site-boosts">
      <h3 className="site-section">{t('site.boosts')}</h3>
      <ul aria-label={t('site.boosts')}>{site.boost.boosts.map(item => <li key={item.id} className="site-boost" data-active={item.active}>
        <button type="button" className="site-boost-toggle" aria-pressed={item.active} title={t(item.active ? 'site.boostTurnOff' : 'site.boostTurnOn')}
          onClick={() => command({ method: 'site.boostToggle', id: item.id })}>
          <span className="site-boost-icon"><Icon name="brush" /></span>
          <span className="site-boost-text"><span className="site-boost-name">{item.name}</span>
            <small>{t(item.active ? 'site.boostOn' : 'site.boostOff')}</small></span>
        </button>
        <button type="button" className="site-boost-edit" aria-label={t('site.boostEditNamed', { name: item.name })} title={t('site.boostEdit')}
          onClick={() => command({ method: 'site.boostEditor', id: item.id })}><Pencil size={14} aria-hidden="true" /></button>
      </li>)}</ul>
    </div>}
    {/* Built-in ad blocker (uBlock Origin), Sol's own control: on or off for this site. */}
    {/* A reader page is Sol's own: no blocker, extensions or site settings for it. */}
    {blocker && !site.reader && <div className="site-group site-blocker">
      <label className="site-switch"><span>{t('site.blocker')}<small>{blocker.enabled ?
          t('site.blockerCount', { count: blocker.blocked }) : t('site.blockerOff')}</small></span>
        <input type="checkbox" role="switch" checked={blocker.enabled} aria-label={t('site.blocker')}
          onChange={event => setBlocker(event.target.checked)} /></label>
    </div>}
    {/* Chromium runs no extensions in a private window. */}
    {extensionsAvailable && !site.reader && <div className="site-group">
      <h3 className="site-section">{t('settings.extensions.title')}</h3>
      <ul className="site-extensions" aria-label={t('settings.extensions.title')}>
        {extensions.map(item => <li key={item.id}>
          <button type="button" className="site-extension" title={item.name} aria-label={t('downloads.open', { name: item.name })}
            disabled={!item.popup && !item.options && !item.action} onClick={() => command({ method: 'extension.open', id: item.id })}
            onContextMenu={event => { event.preventDefault(); command({ method: 'extension.menu', id: item.id, x: Math.round(event.clientX), y: Math.round(event.clientY) }); }}>
            {item.icon ? <img src={item.icon} alt="" draggable={false} /> : <span className="site-extension-letter">{[...item.name][0]?.toUpperCase()}</span>}
          </button></li>)}
        <li><button type="button" className="site-extension site-extension-add" title={t('site.addExtensions')} aria-label={t('site.addExtensions')}
          onClick={() => command({ method: 'extension.store' })}><Icon name="plus" /></button></li>
      </ul>
    </div>}
    {(decided.length > 0 || live) && <div className="site-group">
      {liveNotice}
      {decided.length > 0 && <ul className="site-switches">{decided.map(({ key, value }) =>
        <li key={key}><label className="site-switch">
          <span>{t(`site.permission.${key}`)}</span>
          <input type="checkbox" role="switch" checked={value === 'allow'} aria-label={t(`site.permission.${key}`)}
            onChange={event => set(key, event.target.checked ? 'allow' : 'block')} />
        </label></li>)}</ul>}
      {changed && <button type="button" className="popover-text-button site-reload" onClick={reload}><Icon name="reload" />{t('site.reload')}</button>}
    </div>}
    {/* This site's volume, 0-200 % (engine patch red_22; site/site_volume.h). */}
    {site.origin && level !== undefined && <div className="site-group site-volume">
      <div className="site-volume-head">
        <span id="site-volume-label">{t('site.volume')}</span>
        {level !== VOLUME.normal ? <button type="button" className="site-volume-value" title={t('site.volumeReset')}
            aria-label={t('site.volumeReset')} onClick={() => saveLevel(VOLUME.normal)}>{t('site.volumeValue', { percent: level })}</button>
          : <span className="site-volume-value">{t('site.volumeValue', { percent: level })}</span>}
      </div>
      <input type="range" className="site-volume-slider" min={VOLUME.min} max={VOLUME.max} step={VOLUME.step} value={level}
        aria-labelledby="site-volume-label" aria-valuetext={t('site.volumeValue', { percent: level })}
        style={{ '--fill': `${(level / VOLUME.max) * 100}%` } as CSSProperties}
        onChange={event => { const value = Number(event.target.value); setLevel(value); void volume(value, false).catch(() => undefined); }}
        onPointerUp={event => saveLevel(Number(event.currentTarget.value))}
        onKeyUp={event => saveLevel(Number(event.currentTarget.value))} />
    </div>}
    {/* Arc: per-site Automatic Picture-in-Picture (off unless enabled). */}
    {site.origin && site.autoPip !== undefined && <div className="site-group">
      <label className="site-switch"><span>{t('site.autoPip')}</span>
        <input type="checkbox" role="switch" checked={pip ?? false} aria-label={t('site.autoPip')}
          onChange={event => { const value = event.target.checked; setPip(value); autoPip(value).catch(() => setPip(site.autoPip)); }} /></label>
    </div>}
    <footer className="site-main-footer">
      <button type="button" className="site-security" aria-label={t('site.connection')} data-secure={secure} disabled={!site.origin}
        onClick={() => setView('permissions')}>
        <Icon name={secure ? 'lock' : 'globe'} /><span>{site.reader ? t('site.reader') : !site.origin ? t('site.browserPage') : secure ? t('site.secure') : t('site.insecure')}</span>
      </button>
      <button type="button" className="site-more" aria-label={t('site.more')} onClick={event => {
        const box = event.currentTarget.getBoundingClientRect();
        command({ method: 'site.menu', x: Math.round(box.left), y: Math.round(box.bottom + 4) });
      }}><Icon name="more" /></button>
    </footer>
  </section>;
}
