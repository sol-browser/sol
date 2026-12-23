import type { CalendarMeeting } from '../../../packages/browser-contracts/src';

export function calendarTile(meetings: CalendarMeeting[], id: string, now: number) {
  return nextMeeting(meetings.filter(item => item.id === id), now, Infinity);
}

export function nextMeeting(meetings: CalendarMeeting[], now: number, horizon = 3600000) {
  let next: CalendarMeeting | undefined;
  for (const meeting of meetings) {
    if (now >= meeting.expires || now >= meeting.end || meeting.start - now > horizon) continue;
    if (!next || meeting.start < next.start) next = meeting;
  }
  if (!next) return;
  const minutes = Math.max(0, Math.ceil((next.start - now) / 60000));
  return { meeting: next, minutes, canJoin: minutes <= 10 };
}
