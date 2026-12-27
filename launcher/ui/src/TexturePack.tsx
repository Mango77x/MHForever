import { useEffect, useState, type ReactElement } from 'react';
import { api, onEvent, type PackReview, type State } from './bridge';

const bytes = (n: number) => (n >= 1 << 30 ? `${(n / (1 << 30)).toFixed(1)} GB` : `${Math.max(1, Math.round(n / (1 << 20)))} MB`);
const count = (n: number) => n.toLocaleString('en');
// The launcher's summary ("6124 textures (textures_FU_EU.ini)") without the ini's name, which says nothing to a player.
const packSummary = (summary?: string) => (summary ?? '').replace(/\s*\([^)]*\.ini\)/i, '').replace(/\d+/, (n) => count(Number(n)));

// Game settings > Texture pack: an HD texture pack in PPSSPP's format (a folder with textures.ini, such as KHD) for this
// copy of the game. On Android, which gives no path to the folder, the pack is copied as soon as it is chosen.
// Elsewhere, choosing a folder reviews the pack first (the ini this release uses, how many textures, missing
// images, size); nothing is used or copied until the player says how: copied into MHForever's folder (it keeps working
// if the download is deleted), or used where it is (no space taken, but it must stay there).
export function TexturePackSection({ state, onState, say, toggle, isPs2 = false }: {
  state: State;
  onState: (s: State) => void;
  say: (text: string) => void;
  toggle: (props: { on: boolean; onToggle: () => void; label: string }) => ReactElement;
  isPs2?: boolean; // a pack in PCSX2's format, which has no ini
}) {
  const [review, setReview] = useState<PackReview | null>(null);
  const [copying, setCopying] = useState<{ progress: number; file: string } | null>(null);
  const [confirmRemove, setConfirmRemove] = useState(false);
  const s = state.settings;
  const pack = s.texturePack ?? '';

  useEffect(() => onEvent((e) => {
    if (e.type === 'texturePackProgress') setCopying({ progress: e.progress, file: e.file });
    else if (e.type === 'texturePackDone') {
      setCopying(null);
      setReview(null);
      say('Texture pack copied and enabled');
    } else if (e.type === 'texturePackFailed') {
      setCopying(null);
      if (e.message !== 'Cancelled') say(e.message);
    }
  }), [say]);

  const run = (mode: Parameters<typeof api.mhf_texturePack>[0]) => api.mhf_texturePack(mode).then((r) => {
    onState(r.state);
    if (r.error) say(r.error);
    return r;
  });
  const choose = () => run('review').then((r) => {
    if (r.copying) setCopying({ progress: 0, file: '' });
    else if (r.picked && r.review) {
      setReview(r.review);
      if (!r.review.ok) say(r.review.error);
    }
  });

  return (
    <>
      <div className="srow">
        <div className="slabel">
          <b>HD textures</b>
          <span className="prose">{isPs2
            ? "Replaces the game's textures with a PCSX2-format pack. Select the pack's folder."
            : "Replaces the game's textures with a PPSSPP-format pack. Select the folder that contains textures.ini."}</span>
          {pack ? (
            <>
              <span className="path">{pack}</span>
              <span>{state.texturePackMissing
                ? 'The folder is gone. Select the pack again.'
                : `${packSummary(s.texturePackSummary)}${state.texturePackInstalled ? ' · Stored in MHForever' : ' · Loaded from its folder'}`}</span>
            </>
          ) : (
            <span className="path">No pack selected</span>
          )}
        </div>
        <div className="row-actions">
          {!copying && <button className="ghost mid" onClick={choose}>{pack ? 'Change…' : 'Choose a pack…'}</button>}
          {pack && !copying && !confirmRemove && (
            <button className="ghost mid" onClick={() => (state.texturePackInstalled ? setConfirmRemove(true) : run('none'))}>Remove</button>
          )}
          {confirmRemove && (
            <>
              <button className="ghost mid danger" onClick={() => run('none').then(() => { setConfirmRemove(false); say('Texture pack deleted'); })}>Delete the copy</button>
              <button className="ghost mid" onClick={() => setConfirmRemove(false)}>Keep it</button>
            </>
          )}
          {pack && toggle({ on: !!s.texturePackEnabled, onToggle: () => run(s.texturePackEnabled ? 'off' : 'on'), label: 'Use the texture pack' })}
        </div>
      </div>

      {review && review.ok && !copying && (
        <div className="srow" style={{ flexDirection: 'column', alignItems: 'stretch', gap: 10 }}>
          <div className="slabel">
            <b>Pack ready</b>
            <span className="path">{review.folder}</span>
            <span>
              {review.label} · {count(review.keys)} textures · {bytes(review.bytes)}
              {review.missing ? ` · ${count(review.missing)} missing (original textures used instead)` : ''}
            </span>
            {review.installed && <span>Already stored in MHForever.</span>}
            {review.warnings.map((w) => <span key={w} className="prose">{w}</span>)}
          </div>
          <div className="row-actions">
            {!review.installed && <button className="ghost mid" onClick={() => run('copy').then((r) => { if (!r.error) setCopying({ progress: 0, file: '' }); })}>Copy to MHForever</button>}
            <button className="ghost mid" onClick={() => run('use').then((r) => { if (!r.error) { setReview(null); say('Texture pack enabled'); } })}>Load from folder</button>
            <button className="ghost mid" onClick={() => setReview(null)}>Cancel</button>
          </div>
        </div>
      )}

      {copying && (
        <div className="srow" style={{ flexDirection: 'column', alignItems: 'stretch', gap: 10 }}>
          <div className="slabel">
            <b>Copying the texture pack… {Math.round(copying.progress * 100)}%</b>
            <span className="path">{copying.file}</span>
          </div>
          <div className="progress" aria-hidden="true"><div style={{ width: `${Math.round(copying.progress * 100)}%` }} /></div>
          <div className="row-actions">
            <button className="ghost mid" onClick={() => run('cancel')}>Cancel</button>
          </div>
        </div>
      )}
    </>
  );
}
