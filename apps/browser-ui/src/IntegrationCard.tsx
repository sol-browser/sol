import { useEffect, useLayoutEffect, useRef, useState, type CSSProperties } from 'react';
import { useMessages } from './i18n';
import { pullStatusKey, type IntegrationCard as Card } from './integrations';
import { Icon } from './Icon';

import { CheckCircle2, Clock3, FileText, MessageSquare, PenTool, XCircle } from 'lucide-react';

function PullPreview({ row, avatar, onOpen }: { avatar?: string; row: NonNullable<Card['pull']>; onOpen: () => void }) {
  const t = useMessages();
  const Check = row.checks === 'success' ? CheckCircle2 : row.checks === 'failure' ? XCircle : Clock3;
  const statusKey = row.status ? pullStatusKey(row.status) : undefined;
  const status = row.draft ? t('sidebar.live.draft') : statusKey ? t(statusKey) : row.status || t('sidebar.live.open');
  return <button className="pull-preview" type="button" onClick={onOpen} title={row.repo}>
    <strong>{row.title}</strong>
    <span className="pull-meta">
      {row.author && <>{avatar ? <img className="pull-avatar" src={avatar} alt="" /> :
        <span className="pull-avatar" aria-hidden="true">{row.author.slice(0, 1).toUpperCase()}</span>}
        <span className="pull-author">{row.author}</span></>}
      <span>{status}</span>
      <span>#{row.number}</span>
    </span>
    <span className="pull-details">
      <span className="pull-repo">{row.repo}</span>
      {row.comments !== undefined && <span><MessageSquare size={12} />{row.comments}</span>}
      {row.checks && <span data-checks={row.checks}><Check size={13} />{t(`sidebar.live.${row.checks}`)}</span>}
    </span>
  </button>;
}

const hourLabel = new Intl.DateTimeFormat(undefined, { hour: 'numeric', timeZone: 'UTC' });
const timeLabel = new Intl.DateTimeFormat(undefined, { hour: 'numeric', minute: '2-digit', timeZone: 'UTC' });
const hourHeight = 40;
const localMinute = (date: Date) => date.getHours() * 60 + date.getMinutes();
const relativeVisit = new Intl.RelativeTimeFormat(undefined, { numeric: 'auto' });

function VisitTime({ visitedAt, now }: { visitedAt: number; now: number }) {
  const minutes = Math.max(0, Math.floor((now - visitedAt) / 60000));
  const label = minutes === 0 ? relativeVisit.format(0, 'second') : minutes < 60 ? relativeVisit.format(-minutes, 'minute') :
    minutes < 1440 ? relativeVisit.format(-Math.floor(minutes / 60), 'hour') : relativeVisit.format(-Math.floor(minutes / 1440), 'day');
  const date = new Date(visitedAt);
  return <time dateTime={date.toISOString()} title={date.toLocaleString()}>{label}</time>;
}

function CalendarNow({ active }: { active: boolean }) {
  const t = useMessages();
  const [now, setNow] = useState(() => new Date());
  useEffect(() => {
    if (!active) return;
    let timer: number;
    const update = () => {
      const date = new Date();
      setNow(date);
      timer = window.setTimeout(update, 60000 - date.getTime() % 60000);
    };
    update();
    return () => window.clearTimeout(timer);
  }, [active]);
  const minute = localMinute(now);
  const label = timeLabel.format(minute * 60000);
  return <div className="integration-now" style={{ '--now-position': `${minute / 14.4}%` } as CSSProperties}>
    <time dateTime={now.toISOString()} aria-label={t('integrations.now', { time: label })}>{label}</time>
  </div>;
}

function CalendarAgenda({ items, open, join, active }: { items: Card['items']; open: (index: number) => void;
  join: (index: number) => void; active: boolean }) {
  const t = useMessages();
  const entries = items.map((item, index) => ({ item, index }));
  const timed = entries.flatMap(entry => entry.item.startMinute === undefined ? [] : [{ ...entry, start: entry.item.startMinute }])
    .sort((a, b) => a.start - b.start);
  const untimed = entries.filter(({ item }) => item.startMinute === undefined);
  const viewport = useRef<HTMLDivElement>(null);
  useLayoutEffect(() => {
    if (active && viewport.current) viewport.current.scrollTop = (new Date().getHours() - 1) * hourHeight;
  }, [active]);

  // Cluster overlapping blocks and reuse a free lane inside each cluster.
  const groups: { end: number; lanes: number[]; events: (typeof timed[number] & { end: number; lane: number })[] }[] = [];
  for (const event of timed) {
    let group = groups.at(-1);
    if (!group || event.start >= group.end) {
      group = { end: 0, lanes: [], events: [] };
      groups.push(group);
    }
    const end = Math.min(1440, Math.max(event.start + 32, event.item.endMinute ?? 0));
    const free = group.lanes.findIndex(until => until <= event.start);
    const lane = free === -1 ? group.lanes.length : free;
    group.lanes[lane] = end;
    group.end = Math.max(group.end, end);
    group.events.push({ ...event, end, lane });
  }
  return <>
    {untimed.length > 0 && <>
      <p className="integration-untimed-label">{t('integrations.otherEvents')}</p>
      <ul className="integration-untimed">{untimed.map(({ item, index }) => <li className="integration-item" key={item.token}>
        <button type="button" className="archive-row" title={item.title} onClick={() => open(index)}>
          <span className="archive-text"><span>{item.title}</span></span>
        </button>
        {item.join && <button type="button" className="popover-text-button integration-join" onClick={() => join(index)}>{t('integrations.join')}</button>}
      </li>)}</ul>
    </>}
    <div className="integration-agenda" ref={viewport} aria-label={t('integrations.agenda')}>
      <div className="integration-day" style={{ '--hour-height': `${hourHeight}px` } as CSSProperties}>
        <ol className="integration-hours" aria-hidden="true">
          {Array.from({ length: 24 }, (_, hour) => <li key={hour} className="integration-hour">{hourLabel.format(hour * 3600000)}</li>)}
        </ol>
        <div className="integration-events">
          {groups.flatMap(group => group.events.map(({ item, index, start, end, lane }) => {
            const time = `${timeLabel.format(start * 60000)}${item.endMinute === undefined ? '' : ` – ${timeLabel.format(item.endMinute * 60000)}`}`;
            return <div key={item.token} className="integration-event" data-compact={end - start < 48}
              style={{ top: `${start / 14.4}%`, height: `${(end - start) / 14.4}%`,
                left: `${lane * 100 / group.lanes.length}%`, width: `${100 / group.lanes.length}%` }}>
              <button type="button" className="integration-event-open" title={`${item.title} · ${time}`} onClick={() => open(index)}>
                <span>{item.title}</span><small>{time}</small>
              </button>
              {item.join && <button type="button" className="popover-text-button integration-join" aria-label={t('integrations.join')} title={t('integrations.join')} onClick={() => join(index)}>
                <Icon name="camera" />
              </button>}
            </div>;
          }))}
        </div>
        <CalendarNow active={active} />
      </div>
    </div>
  </>;
}

export function IntegrationCard({ card, open, join, control, active }: { card: Card; active: boolean; open: (index: number) => void;
  join: (index: number) => void; control: (action: 'open' | 'refresh' | 'compose' | 'createFigma' | 'createNotion' | 'createEvent' | 'account' | 'history') => void }) {
  const t = useMessages();
  const mail=card.kind==='mail', calendar=card.kind==='calendar', figma=card.service==='figma';
  if (card.pull) return <section className="popover integration-popover" data-service="github" aria-label="GitHub">
    <PullPreview row={card.pull} avatar={card.avatar} onOpen={() => control('open')} />
  </section>;
  const notion = card.service === 'notion';
  const documents = figma || notion;
  const hasAddAction = documents || (mail && card.composeAvailable === true);
  const addLabel = notion ? t('integrations.newPage') : figma ? t('command.action.newFigmaDesign') : t('integrations.compose');
  const now = documents ? Date.now() : 0;
  return <section className="popover integration-popover" data-kind={card.kind} data-service={card.service}
    data-add-action={hasAddAction} aria-label={t('integrations.preview', { name: card.name })}>
    {hasAddAction &&
      <button type="button" className="popover-text-button integration-add" data-action={notion ? 'createNotion' : figma ? 'createFigma' : 'compose'} aria-label={addLabel} title={addLabel} onClick={()=>control(notion ? 'createNotion' : figma ? 'createFigma' : 'compose')}><Icon name="plus" /></button>
    }
    {figma && card.loading ? <div className="figma-loading" role="status" aria-label={t('integrations.loading')}>
      <span /><span /><span /><span />
    </div> : card.loading ? <p className="popover-empty" role="status">{mail?t('integrations.inboxLoading'):t('integrations.loading')}</p> : card.source === 'signedOut' || card.source === 'unavailable' ?
      <p className="popover-empty" role="status">{card.source === 'signedOut' ? t('integrations.signIn', {name: card.name}) : t('integrations.accountUnavailable')}</p>
      : card.status==='openTab' ? <>
      <p className="popover-empty">{t('integrations.openPinned')}</p>{!mail && <button className="popover-text-button" onClick={()=>control('open')}>{t('downloads.open', { name: card.name })}</button>}
    </> : card.status==='unsupported' ? <>
      <p className="popover-empty">{mail?t('integrations.inboxUnavailable'):t('integrations.calendarUnknown')}</p>
      {!mail && <button className="popover-text-button" onClick={()=>control('open')}>{t('downloads.open', { name: card.name })}</button>}
    </> : calendar ? <CalendarAgenda items={card.items} open={open} join={join} active={active} /> : card.items.length && mail ?
      <ul className="integration-mail-feed">{card.items.map((item, index) => <li className="integration-item" key={item.token}>
        <button type="button" className="archive-row integration-message" title={item.title} onClick={() => open(index)}>
          <span className="integration-message-heading">
            <strong>{item.detail || item.title}</strong>
            {item.displayTime && <span className="integration-message-time" title={item.displayTime}>{item.displayTime}</span>}
          </span>
          {item.detail && <span className="integration-message-subject">{item.title}</span>}
        </button>
      </li>)}</ul> : card.items.length && documents ?
      <ul className="integration-figma-feed">{card.items.map((item, index) => <li className="integration-item" key={item.url}>
        <button type="button" className="archive-row integration-figma-row" title={item.title || item.url} onClick={() => open(index)}>
          {figma ? <PenTool size={17} /> : <FileText size={18} />}
          <span className="archive-text"><span>{item.title || item.url}</span>
            {item.visitedAt !== undefined && <VisitTime visitedAt={item.visitedAt} now={now} />}</span>
        </button>
      </li>)}</ul> : card.items.length ?
      <ul>{card.items.map((item, index) => <li className="integration-item" key={item.url??item.token}><button className="archive-row" title={item.title || item.url} onClick={() => open(index)}>
        <Icon name="history" /><span className="archive-text"><span>{item.title || item.url}</span>
          {(item.detail||item.url) && <span>{item.detail || (item.url?new URL(item.url).hostname:'')}</span>}</span><Icon name="arrow" className="archive-go" />
      </button></li>)}</ul> :
      <p className="popover-empty">{mail ? t('integrations.noMail') : card.source === 'account' ? t('integrations.noAccountItems') : t('integrations.noPages')}</p>}
    {documents && card.source && <footer className="integration-source">
      {card.source === 'history' ?
        <button type="button" data-action="account" disabled={card.loading} className="popover-text-button" onClick={() => control('account')}>
          {t('integrations.accountRecents', { name: card.name })}
        </button> : <>
          {notion && <button type="button" data-action="history" className="popover-text-button" onClick={() => control('history')}>{t('integrations.useHistory')}</button>}
          {card.source === 'signedOut' && <button type="button" className="popover-text-button" onClick={() => control('open')}>{t('downloads.open', {name: card.name})}</button>}
          <button type="button" disabled={card.loading} className="popover-text-button" aria-label={t('integrations.refresh')} onClick={() => control('refresh')}><Icon name="reload" /></button>
        </>}
    </footer>}
    {calendar && <footer className="integration-controls">
      <button type="button" data-action="createEvent" className="popover-text-button" aria-label={t('integrations.newEvent')} title={t('integrations.newEvent')} onClick={()=>control('createEvent')}><Icon name="plus" /></button>
      <button type="button" className="popover-text-button" aria-label={t('integrations.refresh')} title={t('integrations.refresh')} onClick={()=>control('refresh')}><Icon name="reload" /></button>
      <button type="button" className="popover-text-button" aria-label={t('integrations.openCalendar')} title={t('integrations.openCalendar')} onClick={()=>control('open')}><Icon name="arrow" /></button>
    </footer>}
  </section>;
}
