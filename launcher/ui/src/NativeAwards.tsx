import { useRef, useState } from 'react';
import { awardCount, plaintextSize, questCount, readPlaintextProgress, supportsPlaintextImport, type HunterProgress } from '../../../games/mhfu/tools/plaintextProgress';
import type { Game, LiveHunterProgress } from './bridge';

export function NativeAwards({ game, live }: { game: Game | undefined; live: LiveHunterProgress | null }) {
  const [hunters, setHunters] = useState<HunterProgress[] | null>(null);
  const [slot, setSlot] = useState(0);
  const [error, setError] = useState('');
  const [busy, setBusy] = useState(false);
  const request = useRef(0);
  const [filter, setFilter] = useState<'all' | 'unlocked' | 'locked'>('all');
  const supported = !!game && supportsPlaintextImport(game);
  const currentLive = supported && game?.discId === 'ULES01213' ? live : null;
  const hunter = currentLive?.hunter ?? hunters?.find(h => h.slot === slot);

  async function load(file: File) {
    const id = ++request.current;
    setHunters(null); setError(''); setSlot(0); setBusy(true);
    try {
      if (file.size !== plaintextSize) throw new Error('This is not a fully decrypted plaintext export of the expected size.');
      const rows = readPlaintextProgress(await file.arrayBuffer());
      if (id !== request.current) return;
      setHunters(rows); setSlot(rows[0]?.slot ?? 0);
    } catch (e) {
      if (id === request.current) setError(e instanceof Error ? e.message : 'Cannot read this file.');
    } finally { if (id === request.current) setBusy(false); }
  }

  return <section className="achievement-panel" aria-labelledby="guild-awards-title">
    <h3 id="guild-awards-title">In-game awards</h3>
    <p>{game ? game.title + ' · ' + game.discId : 'No supported game selected.'}</p>
    {!supported ? <p className="muted">Native award import is not available for this copy. No progress is inferred.</p> : <>
      <p className="muted">Experimental, manual import of an already fully decrypted Western 1.01 MHFU save. This does not read normal encrypted saves, identify the originating disc or verify the file's authenticity. Only import an export from your own matching copy. Results are not yet validated in MHForever.</p>
      {currentLive && <p role="status">Live character · Slot {currentLive.hunter.slot} · {currentLive.saved ? "Confirmed save" : "Unsaved progress"}</p>}
      {!currentLive && <label>Plaintext export <input type="file" disabled={busy} onChange={e => {
        const file = e.currentTarget.files?.[0]; e.currentTarget.value = ''; if (file) void load(file);
      }} /></label>}
      {busy && <p role="status">Reading local file…</p>}
      {error && <p role="alert">{error}</p>}
      {!currentLive && hunters && hunters.length === 0 && <p role="status">No occupied character slots found.</p>}
      {!currentLive && hunters && hunters.length > 0 && <div className="achievement-filters" role="group" aria-label="Character slot">
        {hunters.map(h => <button key={h.slot} className="ghost mid" aria-pressed={slot === h.slot} onClick={() => setSlot(h.slot)}>Slot {h.slot}</button>)}
      </div>}
      {hunter && <>
        <p>Hunter rank {hunter.hunterRank} · {Math.floor(hunter.playSeconds / 3600)}h {Math.floor(hunter.playSeconds % 3600 / 60)}m {currentLive && !currentLive.saved ? "live" : "saved"} play time</p>
        <p>{hunter.awards.length} / {awardCount} award flags set</p>
        <progress aria-label="Native awards" max={awardCount} value={hunter.awards.length} />
        <p>{hunter.quests.length} / {questCount} mapped quest flags set (distinct quests, not repeat clears)</p>
        <progress aria-label="Mapped quest flags" max={questCount} value={hunter.quests.length} />
        <div className="achievement-filters" role="group" aria-label="Filter native awards">
          {(['all', 'unlocked', 'locked'] as const).map(f => <button key={f} className="ghost mid" aria-pressed={filter === f} onClick={() => setFilter(f)}>{f === 'all' ? 'All' : f === 'unlocked' ? 'Unlocked' : 'Locked'}</button>)}
        </div>
        <ul className="achievement-list">
          {Array.from({ length: awardCount }, (_, id) => id).filter(id => filter === 'all' || hunter.awards.includes(id) === (filter === 'unlocked')).map(id => {
            const unlocked = hunter.awards.includes(id);
            return <li key={id} className="achievement-entry" data-status={unlocked ? 'unlocked' : 'locked'}><strong>Award {id + 1}</strong><span className="achievement-status">{unlocked ? 'Unlocked' : 'Locked'}</span></li>;
          })}
        </ul>
        <details><summary>Mapped quest IDs ({hunter.quests.length})</summary><p>{hunter.quests.join(', ') || 'None'}</p></details>
        <details><summary>Monster records ({hunter.monsters.length})</summary>
          {hunter.monsters.map(m => <p key={m.id}>ID {m.id}: {m.kills} kills · {m.captures} captures · size {m.minSize || '—'} / {m.maxSize || '—'}</p>)}
          <p className="muted">Sizes are raw recorded percentages, not crown classifications.</p>
        </details>
        {!currentLive && <button className="ghost mid" onClick={() => { ++request.current; setHunters(null); setError(''); setSlot(0); }}>Clear imported progress</button>}
      </>}
      <p className="muted">No file contents are uploaded or saved. Manual imports must be refreshed manually. Live data is available only if a validated runtime sends it. Award labels use numeric identifiers until original descriptions can be supplied legally.</p>
    </>}
  </section>;
}
