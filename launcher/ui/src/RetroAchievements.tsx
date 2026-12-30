// RetroAchievements, casual mode (docs/21-retroachievements.md): signing in in Settings, and the chosen copy's
// achievements on Home. The password goes to RetroAchievements once and is never kept; the launcher keeps the login
// token and never gives it to this page.
import { useEffect, useState } from 'react';
import { api, onEvent, type Game, type RaAchievement, type RaGame, type State } from './bridge';
import { GuildDivider, SharpnessGauge } from './GuildArt';

const grouped = (n: number) => Math.round(n).toLocaleString('en-US');

// RetroAchievements' "RA" mark, from their own server as the badges are (not shipped with MHForever); hidden when it
// cannot be loaded (offline). It names the service the section is about, nothing more.
const kLogo = 'https://static.retroachievements.org/assets/images/ra-icon.webp';
export function RaLogo({ size }: { size: number }) {
  const [failed, setFailed] = useState(false);
  if (failed) return null;
  return <img className="ra-logo" src={kLogo} alt="" aria-hidden="true" style={{ height: size }} onError={() => setFailed(true)} />;
}

// The account's points as RetroAchievements counts them: hardcore and casual apart. MHForever's unlocks are casual.
const accountPoints = (hardcore: number, casual: number) =>
  hardcore > 0 ? `${grouped(hardcore)} hardcore points · ${grouped(casual)} casual points` : `${grouped(casual)} casual points`;

/** Settings: sign in, the account, achievements in games on or off, sign out. */
export function RetroAchievementsSection({ state }: { state: State }) {
  const ra = state.retroAchievements;
  const [user, setUser] = useState('');
  const [password, setPassword] = useState('');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const signIn = async () => {
    if (!user.trim() || !password || busy) return;
    setBusy(true);
    setError('');
    try {
      const r = await api.mhf_raSignIn(user.trim(), password);
      if (r.ok) setUser('');
      else setError(r.error ?? 'The sign-in failed.');
    } catch {
      setError('The sign-in failed.');
    } finally {
      setPassword(''); // never kept here either
      setBusy(false);
    }
  };
  if (ra?.signedIn) {
    return (
      <>
        <div className="srow">
          <div className="ra-account">
            {ra.avatarUrl ? <img className="ra-avatar" src={ra.avatarUrl} alt="" /> : <span className="ra-avatar" />}
            <div className="slabel"><b>{ra.displayName || ra.user}</b><span className="prose">{accountPoints(ra.pointsHardcore ?? 0, ra.points)}</span></div>
          </div>
          <button className="ghost mid" onClick={() => void api.mhf_raSignOut()}>Sign out</button>
        </div>
        <div className="srow">
          <div className="slabel"><b>Achievements in games</b>
            <span className="prose">Unlocks achievements while you play Freedom, Freedom Unite and Portable 3rd, on the copies RetroAchievements lists. Off plays without signing in.</span>
          </div>
          <button className={'tog' + (ra.enabled ? ' on' : '')} role="switch" aria-checked={ra.enabled} aria-label="Achievements in games"
            onClick={() => void api.mhf_raSetEnabled(!ra.enabled)} />
        </div>
      </>
    );
  }
  return (
    <div className="srow" style={{ alignItems: 'flex-start' }}>
      <div className="slabel">
        <b>Sign in</b>
        <span className="prose">Casual mode. Your password is sent once to RetroAchievements and never stored. No account yet? Create one at retroachievements.org.</span>
        {error && <span className="prose art-error" role="alert">{error}</span>}
      </div>
      <form className="ra-form" onSubmit={(e) => { e.preventDefault(); void signIn(); }}>
        <input className="text-input" aria-label="RetroAchievements user name" placeholder="User name" autoComplete="username"
          spellCheck={false} maxLength={64} value={user} disabled={busy} onChange={(e) => setUser(e.target.value)} />
        <input className="text-input" aria-label="RetroAchievements password" placeholder="Password" type="password"
          autoComplete="current-password" maxLength={256} value={password} disabled={busy} onChange={(e) => setPassword(e.target.value)} />
        <button className="ghost mid" type="submit" disabled={busy || !user.trim() || !password}>{busy ? 'Signing in…' : 'Sign in'}</button>
      </form>
    </div>
  );
}

/** Home: the chosen copy's achievements, what the player unlocked first. */
// An achievement's page on retroachievements.org, in the player's browser. Android's app opens a link the page follows
// in the browser (MainActivity); elsewhere the launcher asks the system.
function openAchievement(state: State, id: number) {
  if (state.platform === 'android') {
    window.location.href = `https://retroachievements.org/achievement/${id}`;
    return;
  }
  api.mhf_raOpenAchievement(id);
}

export function AchievementsCard({ state, game, onSettings }: { state: State; game: Game; onSettings: () => void }) {
  const ra = state.retroAchievements;
  const signedIn = Boolean(ra?.signedIn);
  const [data, setData] = useState<RaGame | null>(null);
  const [loading, setLoading] = useState(false);
  const [all, setAll] = useState(false);
  const [played, setPlayed] = useState(0); // a game session ended: what it unlocked
  useEffect(() => onEvent((e) => { if (e.type === 'exited') setPlayed((n) => n + 1); }), []);
  useEffect(() => {
    if (!signedIn) { setData(null); return; }
    let live = true;
    setLoading(true);
    api.mhf_raGame(game.discId).then((r) => { if (live) setData(r); }, () => { if (live) setData({ ok: false, error: 'RetroAchievements could not be reached.' }); })
      .finally(() => { if (live) setLoading(false); });
    return () => { live = false; };
  }, [signedIn, game.discId, ra?.user, played]);
  useEffect(() => setAll(false), [game.discId]);
  // By set (the game's own first, then its subsets), what the player unlocked first in each.
  const sets = data?.ok ? (data.sets ?? []) : [];
  const bySet = sets.map((_, i) => (data?.achievements ?? []).filter((a) => (a.set ?? 0) === i)
    .sort((a, b) => Number(b.unlocked) - Number(a.unlocked)));
  const core = bySet[0] ?? (data?.ok ? data.achievements ?? [] : []);
  const total = bySet.reduce((n, l) => n + l.length, 0);
  const badges = (list: RaAchievement[]) => (
    <div className="ra-badges">
      {list.map((a) => (
        <button key={a.id} type="button" className={'ra-badge-button' + (a.unlocked ? '' : ' locked')}
          onClick={() => openAchievement(state, a.id)} aria-label={`${a.title}: open on RetroAchievements`}
          title={`${a.title} (${a.points} points)\n${a.description}${a.unlocked ? '' : '\nLocked'}`}>
          <img className="ra-badge" src={a.badgeUrl} alt="" loading="lazy" />
        </button>
      ))}
    </div>
  );
  return (
    <div className="glass lift card ra-card" style={{ gap: 14 }}>
      <span className="eyebrow ra-eyebrow"><RaLogo size={13} />Guild Awards</span>
      <GuildDivider />
      {!signedIn ? (
        <>
          <span className="muted" style={{ fontSize: 13 }}>Sign in to RetroAchievements to unlock achievements while you play (casual mode).</span>
          <div className="row-wrap" style={{ marginTop: 'auto', gap: 10 }}>
            <button className="ghost mid" onClick={onSettings}>Sign in</button>
          </div>
        </>
      ) : loading && !data ? (
        <span className="muted" style={{ fontSize: 13 }}>Loading achievements…</span>
      ) : !data?.ok ? (
        <span className="muted" style={{ fontSize: 13 }}>{data?.error ?? ''}</span>
      ) : (
        <>
          <div style={{ display: 'grid', gridTemplateColumns: 'repeat(2, minmax(0, 1fr))', gap: 14 }}>
            <div style={{ display: 'flex', flexDirection: 'column', gap: 2 }}>
              <span className="stat">{data.unlocked} / {data.total}</span>
              <span className="muted" style={{ fontSize: 13 }}>unlocked</span>
            </div>
            <div style={{ display: 'flex', flexDirection: 'column', gap: 2 }}>
              <span className="stat">{grouped(data.points ?? 0)}</span>
              <span className="muted" style={{ fontSize: 13 }}>of {grouped(data.pointsTotal ?? 0)} points</span>
            </div>
          </div>
          <SharpnessGauge compact percent={data.total ? (100 * (data.unlocked ?? 0)) / data.total : 0} />
          {badges(all ? core : core.slice(0, 12))}
          {sets.slice(1).map((set, i) => (
            <div className="ra-subset" key={set.title + i}>
              <div className="ra-subset-head">
                <span className="ra-subset-name">{set.title}</span>
                <span className="muted">{set.unlocked} / {set.total} · {grouped(set.points)} of {grouped(set.pointsTotal)} points</span>
              </div>
              <div className="ra-progress" aria-hidden="true"><span style={{ width: `${set.total ? (100 * set.unlocked) / set.total : 0}%` }} /></div>
              {all && badges(bySet[i + 1] ?? [])}
            </div>
          ))}
          {total > Math.min(core.length, 12) && <button className="ghost mid" onClick={() => setAll(!all)}>{all ? 'Show fewer' : `Show all ${total}`}</button>}
          {ra?.enabled && !!game.modsOn && <span className="muted" style={{ fontSize: 13 }}>Paused while mods are on. Turn them off in Game settings.</span>}
          {!ra?.enabled && <span className="muted" style={{ fontSize: 13 }}>Achievements are off in games. Turn them on in Settings.</span>}
        </>
      )}
    </div>
  );
}
