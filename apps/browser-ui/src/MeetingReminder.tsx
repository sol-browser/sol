import { useEffect, useState } from 'react';
import { Video, X } from 'lucide-react';
import type { CalendarMeeting } from '../../../packages/browser-contracts/src';
import { useMessages } from './i18n';
import { useIntl } from 'react-intl';
import { calendarTile, nextMeeting } from './meeting-model';

function useMeetingTime(meetings: CalendarMeeting[]) {
  const [, tick] = useState(0);
  const now = Date.now();
  useEffect(() => {
    const expiry = Math.min(...meetings.map(m => m.expires).filter(time => time > now));
    const timer = window.setTimeout(() => tick(n => n + 1), Math.min(60000 - now % 60000, expiry - now));
    return () => window.clearTimeout(timer);
  }, [now, meetings]);
  return now;
}

export function CalendarTile({ meetings, id, favorite }: { meetings: CalendarMeeting[]; id: string; favorite: boolean }) {
  const t = useMessages();
  const intl = useIntl();
  const event = calendarTile(meetings, id, useMeetingTime(meetings));
  if (!event) return null;
  const { meeting, minutes } = event;
  const label = minutes > 60 ? intl.formatTime(meeting.start, {hour:'numeric', minute:'2-digit'})
    : minutes ? t('integrations.tileMinutes', {minutes}) : t('integrations.tileNow');
  const description = meeting.title ? meeting.title + ' · ' + label : label;
  return <span className={favorite ? 'calendar-tile' : 'calendar-pin-time'} role="img" aria-label={description}>{label}</span>;
}

export function MeetingReminder({ meetings, action, busy }: {
  meetings: CalendarMeeting[]; busy: boolean;
  action: (method: 'integration.joinMeeting' | 'integration.dismissMeeting', meeting: CalendarMeeting) => void;
}) {
  const t = useMessages();
  const now = useMeetingTime(meetings);
  const reminder = nextMeeting(meetings.filter(item => !item.tileOnly), now);
  if (!reminder) return null;
  const { meeting, minutes, canJoin } = reminder;
  return <div className="meeting-reminder">
    <Video size={15} aria-hidden="true" />
    <div><strong title={meeting.title}>{meeting.title}</strong>
      <span>{minutes ? t('integrations.startsIn', {minutes}) : t('integrations.inProgress')}</span>
    </div>
    {canJoin && <button type="button" className="meeting-join" title={t('integrations.join')} disabled={busy}
      onClick={() => { if (Date.now() < Math.min(meeting.end, meeting.expires)) action('integration.joinMeeting', meeting); }}>{t('integrations.joinShort')}</button>}
    <button type="button" aria-label={t('integrations.dismiss')} disabled={busy}
      onClick={() => action('integration.dismissMeeting', meeting)}><X size={13} aria-hidden="true" /></button>
  </div>;
}
