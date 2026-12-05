import { useState } from 'react';
import { selectedGame, type State } from './bridge';
import { CheckIcon } from './icons';
import { filterMilestones, launcherMilestones, milestoneSummary, type Milestone, type MilestoneFilter } from './achievementModel';
import './achievements.css';

export function TrophyIcon({ size = 22 }: { size?: number }) {
  return <svg width={size} height={size} viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
    <path d="M7 3h10v6a5 5 0 0 1-10 0V3ZM7 5H3v2a4 4 0 0 0 4 4m10-6h4v2a4 4 0 0 1-4 4M12 14v5m-4 2h8m-8 0v-2h8v2"/>
  </svg>;
}

const filters: readonly { value: MilestoneFilter; label: string }[] = [
  { value: 'all', label: 'All' }, { value: 'unlocked', label: 'Unlocked' },
  { value: 'locked', label: 'Locked' }, { value: 'unavailable', label: 'Unavailable' },
];

function formatProgress(item: Milestone) {
  if (item.current === null) return 'Progress unavailable';
  if (item.unit === 'sessions') return item.current + ' / ' + item.target + ' sessions';
  const hours = Math.floor(item.current / 3600);
  const minutes = Math.floor((item.current % 3600) / 60);
  return hours + 'h ' + minutes + 'm / ' + item.target / 3600 + 'h';
}

export function Achievements({ state }: { state: State }) {
  const [filter, setFilter] = useState<MilestoneFilter>('all');
  const items = launcherMilestones(state.stats);
  const summary = milestoneSummary(items);
  const visible = filterMilestones(items, filter);
  const game = selectedGame(state);

  return (
    <section className="achievement-page">
      <div className="page-title">
        <h2>Achievements</h2>
        <p>Track local progress. No online account or external service is required.</p>
      </div>
      <section className="achievement-panel" aria-labelledby="guild-awards-title">
        <h3 id="guild-awards-title">In-game awards</h3>
        <p>{game ? game.title + ' · ' + game.discId : 'No supported game selected.'}</p>
        <p className="muted">Guild Card awards are not available yet. Game-specific save or runtime support is required before actual awards can be shown.</p>
      </section>
      <section className="achievement-panel" aria-labelledby="launcher-milestones-title">
        <h3 id="launcher-milestones-title">Launcher milestones</h3>
        <p className="muted">These milestones use local play-time and session totals across all games, not a character's in-game progress.</p>
        <div className="achievement-summary" role="status">
          <strong>{summary.unlocked} / {summary.known} known milestones unlocked</strong>
          {summary.percent !== null && <span>{summary.percent}%</span>}
        </div>
        {summary.known > 0 && <progress aria-label="Known launcher milestones unlocked" max={summary.known} value={summary.unlocked} />}
        {summary.known < summary.total && <p className="muted">{summary.total - summary.known} milestones have unavailable progress.</p>}
        <div className="achievement-filters" role="group" aria-label="Filter launcher milestones">
          {filters.map((item) => <button key={item.value} type="button" className="ghost mid" aria-pressed={filter === item.value} onClick={() => setFilter(item.value)}>
            {item.label} ({filterMilestones(items, item.value).length})
          </button>)}
        </div>
        {visible.length === 0 && <p className="muted">No milestones match this filter.</p>}
        <ul className="achievement-list">
          {visible.map((item) => <li className="achievement-entry" key={item.id} data-status={item.status}>
            <span className="achievement-icon"><TrophyIcon size={28} /></span>
            <div className="achievement-detail">
              <strong>{item.title}</strong>
              <span className="muted">{item.description}</span>
              {item.current !== null && <progress aria-label={item.title + ' progress'} max={item.target} value={item.current} />}
              <span className="muted">{formatProgress(item)}</span>
            </div>
            <span className="achievement-status">
              {item.status === 'unlocked' ? <><CheckIcon /> Unlocked</> : item.status === 'locked' ? 'Locked' : 'Unavailable'}
            </span>
          </li>)}
        </ul>
        <p className="muted">Progress refreshes when the launcher records a session. Unlock dates are not available.</p>
      </section>
    </section>
  );
}
