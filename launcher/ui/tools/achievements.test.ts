import assert from 'node:assert/strict';
import test from 'node:test';
import { filterMilestones, launcherMilestones, milestoneSummary } from '../src/achievementModel.ts';

test('a new profile has seven known, locked milestones', () => {
  const items = launcherMilestones({ sessions: 0, secondsPlayed: 0 });
  assert.deepEqual(milestoneSummary(items), { unlocked: 0, known: 7, total: 7, percent: 0 });
  assert.equal(filterMilestones(items, 'locked').length, 7);
});

test('exact thresholds unlock without rounding up earlier', () => {
  const before = launcherMilestones({ sessions: 4, secondsPlayed: 3599 });
  assert.equal(before.find((item) => item.id === 'time-1h')?.status, 'locked');
  const after = launcherMilestones({ sessions: 5, secondsPlayed: 3600 });
  assert.deepEqual(filterMilestones(after, 'unlocked').map((item) => item.id), ['sessions-1', 'sessions-5', 'time-1h']);
});

test('large totals are clamped, with stable unique IDs', () => {
  const items = launcherMilestones({ sessions: 100, secondsPlayed: 999999 });
  assert.equal(new Set(items.map((item) => item.id)).size, items.length);
  assert.ok(items.every((item) => item.current === item.target));
  assert.equal(milestoneSummary(items).percent, 100);
});

test('missing or invalid counters are unknown rather than locked', () => {
  for (const invalid of [-1, NaN, Infinity, 1.5, Number.MAX_SAFE_INTEGER + 1]) {
    const items = launcherMilestones({ sessions: invalid, secondsPlayed: 3600 });
    assert.equal(filterMilestones(items, 'unavailable').length, 3);
    assert.deepEqual(milestoneSummary(items), { unlocked: 1, known: 4, total: 7, percent: 25 });
  }
  assert.equal(milestoneSummary(launcherMilestones(undefined)).percent, null);
});

test('empty summaries and filters are safe, and evaluation is repeatable', () => {
  assert.deepEqual(milestoneSummary([]), { unlocked: 0, known: 0, total: 0, percent: null });
  const stats = Object.freeze({ sessions: 1, secondsPlayed: 2 });
  const items = launcherMilestones(stats);
  assert.deepEqual(items, launcherMilestones(stats));
  assert.deepEqual(filterMilestones(items, 'all'), items);
  assert.deepEqual(stats, { sessions: 1, secondsPlayed: 2 });
});

test('every milestone unlocks exactly at its own threshold', () => {
  for (const item of launcherMilestones({ sessions: 0, secondsPlayed: 0 })) {
    const before = launcherMilestones({ [item.unit]: item.target - 1 });
    const exact = launcherMilestones({ [item.unit]: item.target });
    assert.equal(before.find(m => m.id === item.id)?.status, 'locked');
    assert.equal(exact.find(m => m.id === item.id)?.status, 'unlocked');
  }
});
