export type MilestoneStats = { sessions: number; secondsPlayed: number };
export type MilestoneStatus = 'unlocked' | 'locked' | 'unavailable';
export type MilestoneFilter = 'all' | MilestoneStatus;
export type Milestone = {
  id: string;
  title: string;
  description: string;
  unit: 'sessions' | 'secondsPlayed';
  target: number;
  current: number | null;
  status: MilestoneStatus;
};

type Definition = Omit<Milestone, 'current' | 'status'>;
const definitions: readonly Definition[] = [
  { id: 'sessions-1', title: 'First session', description: 'Record one play session.', unit: 'sessions', target: 1 },
  { id: 'sessions-5', title: 'Back for more', description: 'Record five play sessions.', unit: 'sessions', target: 5 },
  { id: 'sessions-25', title: 'Regular visitor', description: 'Record twenty-five play sessions.', unit: 'sessions', target: 25 },
  { id: 'time-1h', title: 'One hour', description: 'Record one hour of play time.', unit: 'secondsPlayed', target: 3600 },
  { id: 'time-10h', title: 'Ten hours', description: 'Record ten hours of play time.', unit: 'secondsPlayed', target: 36000 },
  { id: 'time-50h', title: 'Fifty hours', description: 'Record fifty hours of play time.', unit: 'secondsPlayed', target: 180000 },
  { id: 'time-100h', title: 'One hundred hours', description: 'Record one hundred hours of play time.', unit: 'secondsPlayed', target: 360000 },
];

// The launcher stores totals across all copies, not per game or character.
// Derive the milestones from the same totals instead of maintaining a second mutable store.
export function launcherMilestones(stats: Partial<MilestoneStats> | null | undefined): Milestone[] {
  return definitions.map((definition) => {
    const value = stats?.[definition.unit];
    const current = typeof value === 'number' && Number.isSafeInteger(value) && value >= 0
      ? Math.min(value, definition.target) : null;
    return { ...definition, current, status: current === null ? 'unavailable' : current === definition.target ? 'unlocked' : 'locked' };
  });
}

export function milestoneSummary(milestones: readonly Milestone[]) {
  const unlocked = milestones.filter((item) => item.status === 'unlocked').length;
  const known = milestones.filter((item) => item.status !== 'unavailable').length;
  return { unlocked, known, total: milestones.length, percent: known > 0 ? Math.floor(100 * unlocked / known) : null };
}

export function filterMilestones(milestones: readonly Milestone[], filter: MilestoneFilter): Milestone[] {
  return milestones.filter((item) => filter === 'all' || item.status === filter);
}
