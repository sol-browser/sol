import { memo, type CSSProperties, type ReactNode } from 'react';
import { ArrowUpRight, Globe, Moon, Pause, Play, SkipBack, SkipForward, Zap } from 'lucide-react';
import type { LiveState } from './easel-live';
import { LiveView } from './EaselLive';
import { arrowPath, CARD_STRIP, linkHost, strokePath, type Item, type PageCard } from './easel-model';
import { useMessages } from './i18n';

export type CardState = 'updating' | 'failed' | 'moved';
type Props = { item: Item; pictureUrl: (id: string) => string; card?: CardState; minute?: number; actions?: CardActions; live?: number; page?: LiveState; interactive?: boolean };
export type CardActions = { open: (url: string) => void; wake: (card: PageCard) => void; sleep: (id: string) => void;
  media: (id: string, action: 'play' | 'pause' | 'previoustrack' | 'nexttrack') => void; said: (id: string, state?: LiveState) => void };

const place = (item: Item): CSSProperties => ({ left: item.x, top: item.y, width: item.w, height: item.h });

const UNITS: [Intl.RelativeTimeFormatUnit, number][] = [['day', 1440], ['hour', 60], ['minute', 1]];
/** "5 minutes ago"; undefined for less than a minute. */
function ago(minutes: number): string | undefined {
  const unit = UNITS.find(([, size]) => minutes >= size);
  return unit && new Intl.RelativeTimeFormat(document.documentElement.lang || 'en', { numeric: 'auto' }).format(-Math.floor(minutes / unit[1]), unit[0]);
}

function Card({ item, pictureUrl, card, minute, actions, live, page, interactive = false }: Omit<Props, 'item' | 'minute'> & { item: PageCard; minute: number }) {
  const t = useMessages();
  const when = ago(minute - item.capturedAt / 60_000) ?? t('easel.card.now');
  const status = card === 'updating' ? t('easel.card.updating') : card ? t(`easel.card.${card}`, { when }) : t('easel.card.updated', { when });
  const session = live !== undefined && page?.session ? page : undefined;
  const title = session?.title || item.title || linkHost(item.url);
  const detail = session?.artist || (live !== undefined ? `${linkHost(item.url)} · ${t('easel.card.live')}`
    : card === 'failed' || card === 'moved' ? status : `${linkHost(item.url)} · ${status}`);
  const button = (label: string, icon: ReactNode, run: () => void) => <button type="button" aria-label={label} title={label}
    onPointerDown={event => event.stopPropagation()} onDoubleClick={event => event.stopPropagation()} onClick={run}>{icon}</button>;
  return <div className="easel-item easel-card" data-item={item.id} data-state={card} data-live={live} style={{ ...place(item), cursor: live !== undefined && interactive ? page?.cursor : undefined }}
    role="group" aria-label={t('easel.card', { title })}>
    <img src={pictureUrl(item.picture)} alt="" draggable={false} style={{ height: item.h - CARD_STRIP }} />
    {live !== undefined && <LiveView live={live} card={item} height={item.h - CARD_STRIP} interactive={interactive} onState={state => actions?.said(item.id, state)} />}
    <div className="easel-card-strip" style={{ height: CARD_STRIP }} title={`${title}\n${item.url}\n${live === undefined ? status : detail}`}>
      <Globe size={16} aria-hidden="true" /><span><strong>{title}</strong><small>{detail}</small></span>
      {session?.previous && button(t('easel.card.previous'), <SkipBack size={15} />, () => actions?.media(item.id, 'previoustrack'))}
      {session && button(t(session.playing ? 'easel.card.pause' : 'easel.card.play'), session.playing ? <Pause size={16} /> : <Play size={16} />, () => actions?.media(item.id, session.playing ? 'pause' : 'play'))}
      {session?.next && button(t('easel.card.next'), <SkipForward size={15} />, () => actions?.media(item.id, 'nexttrack'))}
      {live === undefined ? button(t('easel.card.wake'), <Zap size={15} />, () => actions?.wake(item)) : button(t('easel.card.sleep'), <Moon size={15} />, () => actions?.sleep(item.id))}
      {button(t('easel.card.open'), <ArrowUpRight size={16} />, () => actions?.open(item.url))}
    </div>
  </div>;
}

/** One item of an Easel board as it stands; EaselPage owns pointers and selection. */
export const EaselItem = memo(function EaselItem({ item, pictureUrl, card, minute = 0, actions, live, page, interactive }: Props) {
  const t = useMessages();
  switch (item.type) {
    case 'text':
      return <div className="easel-item easel-text" data-item={item.id} data-color={item.color}
        style={{ ...place(item), width: Math.ceil(item.w) + 1, fontSize: item.size }}>{item.text}</div>;
    case 'picture':
      return <img className="easel-item" data-item={item.id} style={place(item)} src={pictureUrl(item.picture)} alt={t('easel.pictureItem')} draggable={false} />;
    case 'link':
      return <div className="easel-item easel-link" data-item={item.id} style={place(item)} title={item.url}>
        <Globe size={18} aria-hidden="true" /><span><strong>{linkHost(item.url)}</strong><small>{item.url}</small></span></div>;
    case 'page': return <Card {...{ item, pictureUrl, card, minute, actions, live, page, interactive }} />;
    default: {
      // The line itself takes the pointer, not its empty box; a wide clear line makes thin ones easy to hit.
      const shape = item.type === 'stroke' ? <path d={strokePath(item)} /> : item.type === 'arrow' ? <path d={arrowPath(item)} />
        : item.type === 'rect' ? <rect width={item.w} height={item.h} rx={6} />
        : <ellipse cx={item.w / 2} cy={item.h / 2} rx={item.w / 2} ry={item.h / 2} />;
      // Chromium draws nothing in an <svg> without a width or a height: a flat line keeps 1 px.
      return <svg className="easel-item easel-drawing" data-color={item.color} style={{ ...place(item), width: Math.max(1, item.w), height: Math.max(1, item.h) }} aria-hidden="true">
        <g data-item={item.id}><g strokeWidth={Math.max(18, item.width)} stroke="transparent">{shape}</g><g strokeWidth={item.width}>{shape}</g></g></svg>;
    }
  }
});
