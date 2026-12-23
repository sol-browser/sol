import { test } from 'node:test';
import assert from 'node:assert/strict';
import { calendarTile, nextMeeting } from '../apps/browser-ui/src/meeting-model.ts';

const now = Date.UTC(2026, 11, 20, 10);
const min = 60000;
const first = {id:'calendar', revision:1, index:0, title:'Review', start:now + 11*min, end:now + 45*min, expires:now + 4*min};
const other = {...first, index:1, title:'Standup', start:now + 30*min};
test('favorite uses only its own calendar, including events beyond the reminder hour', () => {
  const later = {...first, id:'other', start:now+90*min, end:now+120*min, expires:now+150*min};
  assert.equal(calendarTile([first, later], 'other', now).minutes, 90);
  assert.equal(calendarTile([later], 'other', later.start).minutes, 0);
  assert.equal(calendarTile([later], 'other', later.end), undefined);
  assert.equal(calendarTile([later], 'calendar', now), undefined);
});
test('closest meeting counts down and enables joining in its last ten minutes', () => {
  const pick = time => nextMeeting([other, first], time);
  assert.deepEqual(pick(now), { meeting:first, minutes:11, canJoin:false });
  assert.equal(pick(now + min - 1).canJoin, false);
  assert.equal(pick(now + min).canJoin, true);
  assert.equal(pick(first.expires), undefined);
});
test('skip stale, distant or ended meetings and advance after dismissal', () => {
  const past = {...first, start:now - 5*min, end:now};
  const distant = {...first, start:now + 61*min, end:now + 90*min};
  assert.equal(nextMeeting([past, distant], now), undefined);
  assert.equal(nextMeeting([other],now).meeting,other);
  assert.equal(nextMeeting([{...past, end:now + min}], now).minutes,0);
});
