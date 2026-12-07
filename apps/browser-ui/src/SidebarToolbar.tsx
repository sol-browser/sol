import { useRef } from 'react';
import { useIntl } from 'react-intl';
import { VenetianMask } from 'lucide-react';
import type { Command } from './bridge';
import { AddressButton } from './AddressButton';
import { DownloadRing, DownloadsButton } from './Downloads';
import { Icon } from './Icon';
import { NavigationButtons } from './NavigationButtons';
import { useMessages, type Translate } from './i18n';
import type { SidebarToolbar as Model } from './sidebar-presentation';

export type ToolbarPanel = 'downloads' | 'site' | 'translation';
type Props = {
  toolbar: Model; busy: boolean;
  command: (command: Command) => void;
  panel: (kind: ToolbarPanel, anchor: HTMLElement) => void;
};

// Native places menus and popovers from the button's rectangle (DIP in this document).
function rect(element: HTMLElement) {
  const r = element.getBoundingClientRect();
  return { x: Math.max(0, Math.round(r.x)), y: Math.max(0, Math.round(r.y)),
    width: Math.max(1, Math.round(r.width)), height: Math.max(1, Math.round(r.height)) };
}
function siteLabel(t: Translate, site: NonNullable<Model['site']>) {
  if (site.camera) return t(site.microphone ? 'toolbar.siteCameraMic' : 'toolbar.siteCamera');
  return t(site.microphone ? 'toolbar.siteMic' : 'toolbar.siteSettings');
}

/** The sidebar address layout's header (Zen's single toolbar): what the top bar
 * held, at the top of the sidebar. Both sidebar hosts render it; the docked one
 * is also the window's title bar (its empty space drags the window). */
export function SidebarToolbar({ toolbar, busy, command, panel }: Props) {
  const t = useMessages();
  const { locale } = useIntl();
  const disabled = busy || !toolbar.ready;
  const offer = toolbar.translation?.offer;
  const language = offer ? new Intl.DisplayNames(locale, { type: 'language' }).of(offer.to.replace('_', '-')) ?? offer.to : '';
  const live = !!toolbar.site && (toolbar.site.camera || toolbar.site.microphone);
  const field = useRef<HTMLDivElement>(null);
  return <div className="sidebar-toolbar">
    <div className="sidebar-toolbar-row" role="toolbar" aria-label={t('toolbar.navigation')}>
      <button type="button" className="brand-mark brand-button" data-action="menu" aria-label={t('toolbar.menu')} aria-haspopup="menu"
        disabled={disabled} onClick={e => command({ method: 'menu.main', ...rect(e.currentTarget) })}><Icon name="logo" /></button>
      {toolbar.privateWindow && <span className="sidebar-private" role="note" title={t('toolbar.privateHint')} aria-label={t('toolbar.private')}>
        <VenetianMask size={15} strokeWidth={2} aria-hidden="true" /></span>}
      {/* Docked: hides the sidebar. Floating: pins it (docks it again). */}
      <button type="button" className="icon-button" data-action="sidebar-dock" aria-controls="browser-sidebar" disabled={disabled}
        aria-label={t(toolbar.docked ? 'toolbar.hideSidebar' : 'sidebar.pinPanel')}
        title={t(toolbar.docked ? 'toolbar.hideSidebar' : 'sidebar.pinPanel')}
        onClick={() => command({ method: 'workspace.setSidebarVisible', visible: !toolbar.docked })}><Icon name="sidebar" /></button>
      {toolbar.downloads && <DownloadsButton downloads={toolbar.downloads.items} pulse={toolbar.downloads.started}
        onOpen={button => panel('downloads', button)} />}
      <span className="sidebar-toolbar-space" aria-hidden="true" />
      {toolbar.extensions.length > 0 && <div className="sidebar-extensions" role="group" aria-label={t('toolbar.extensions')}>
        {toolbar.extensions.map(item => <button key={item.id} type="button" className="icon-button extension-button" aria-label={item.name}
          title={item.name} disabled={disabled} onClick={e => command({ method: 'extension.open', id: item.id, ...rect(e.currentTarget) })}
          onContextMenu={e => { e.preventDefault(); e.stopPropagation(); command({ method: 'extension.menu', id: item.id, ...rect(e.currentTarget) }); }}>
          {item.icon ? <img src={item.icon} alt="" draggable={false} /> : <span className="extension-letter">{[...item.name][0]?.toUpperCase()}</span>}
        </button>)}
      </div>}
      <div className="toolbar-navigation sidebar-navigation">
        <NavigationButtons back={!disabled && toolbar.canGoBack} forward={!disabled && toolbar.canGoForward}
          loading={toolbar.loading} reloadEnabled={!disabled && toolbar.reloadable} command={command} />
      </div>
    </div>
    <div ref={field} className="sidebar-address" data-zoom={toolbar.zoom ? 'true' : undefined}>
      {/* The command bar opens over this field (Zen), not in the middle of the window. */}
      {/* The loading strip is at the top of the window in this layout (main.tsx, .window-loading). */}
      <AddressButton url={toolbar.url} disabled={disabled} loading={false}
        onOpen={() => field.current && command({ method: 'address.open', ...rect(field.current) })} />
      <span className="sidebar-address-actions" data-live={live || undefined}>
        {/* The page's zoom when it is not 100%; a click resets it (Ctrl+0). */}
        {toolbar.zoom && <button type="button" className="address-zoom" disabled={disabled} aria-label={t('toolbar.zoom', { zoom: toolbar.zoom })}
          onClick={e => { e.currentTarget.blur(); command({ method: 'navigation.resetZoom' }); }}>{toolbar.zoom}%</button>}
        {toolbar.translation && <button type="button" className="icon-button translation-button" data-action="translation"
          disabled={disabled || !offer?.toolbar} aria-haspopup="dialog"
          aria-label={offer?.phase === 'offer' ? t('toolbar.translateTo', { language }) : t('translation.title')}
          aria-description={offer?.download !== undefined ? t('translation.downloadProgress', { percent: offer.download }) : undefined}
          onClick={e => panel('translation', e.currentTarget)}>
          <DownloadRing active={offer?.download !== undefined} fraction={offer?.download === undefined ? undefined : offer.download / 100}><Icon name="globe" /></DownloadRing>
        </button>}
        <button type="button" className="icon-button copy-link" data-action="copy-link" aria-label={t('toolbar.copy')}
          disabled={disabled || !toolbar.url} onClick={e => { e.currentTarget.blur(); command({ method: 'navigation.copyLink' }); }}
          onContextMenu={e => { e.preventDefault(); e.stopPropagation(); command({ method: 'menu.copy', ...rect(e.currentTarget) }); }}>
          <Icon name="link" /></button>
        {toolbar.site && <button type="button" className="icon-button site-button" data-action="site" disabled={disabled}
          data-live={live || undefined} aria-label={siteLabel(t, toolbar.site)} onClick={e => panel('site', e.currentTarget)}>
          {toolbar.site.camera ? <Icon name="camera" className="media-live" /> : toolbar.site.microphone ? <Icon name="mic" className="media-live" /> : <Icon name="sliders" />}
        </button>}
      </span>
    </div>
  </div>;
}
