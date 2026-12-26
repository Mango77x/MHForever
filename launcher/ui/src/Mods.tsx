import { useEffect, useState, type ReactElement } from 'react';
import { api, type ModDetails, type ModItem, type State } from './bridge';
import { ChevronIcon, CloseIcon } from './icons';

type Run = (action: Parameters<typeof api.mhf_mods>[0], id?: string, value?: string) => ReturnType<typeof api.mhf_mods>;

// What an equipment mod replaces: a list as long as the game's, found by typing.
function Replaces({ mod, details, onChoose }: { mod: ModItem; details?: ModDetails; onChoose: (key: string) => void }) {
  const [text, setText] = useState('');
  const wanted = text.trim().toLowerCase();
  const found = (details?.choices ?? []).filter((c) => c.name.toLowerCase().includes(wanted));
  return (
    <div className="mod-choose">
      <input className="text-input" type="search" placeholder="Search…" value={text} onChange={(e) => setText(e.target.value)} aria-label="Search the equipment" />
      <div className="mod-choices" role="listbox" aria-label={`What ${mod.name} replaces`}>
        {found.map((c) => (
          <button key={c.key} role="option" aria-selected={c.key === mod.choice} className={c.key === mod.choice ? 'on' : ''} onClick={() => onChoose(c.key)}>{c.name}</button>
        ))}
        {details && found.length === 0 && <span className="muted">Nothing by that name.</span>}
      </div>
    </div>
  );
}

function ModRow({ mod, first, last, details, run, say, toggle }: {
  mod: ModItem;
  first: boolean;
  last: boolean;
  details?: ModDetails;
  run: Run;
  say: (text: string) => void;
  toggle: (props: { on: boolean; onToggle: () => void; label: string }) => ReactElement;
}) {
  const [choosing, setChoosing] = useState(false);
  const [removing, setRemoving] = useState(false);
  return (
    <div className="mod-row">
      <div className="mod-line">
        {details?.picture ? <img className="mod-picture" src={details.picture} alt="" onError={(e) => { e.currentTarget.style.visibility = 'hidden'; }} /> : <span className="mod-picture" aria-hidden="true" />}
        <div className="slabel">
          <b>{mod.name}</b>
          <span>{[mod.kind, mod.author && `by ${mod.author}`].filter(Boolean).join(' · ')}</span>
          {mod.replaces && <span>Replaces <strong>{mod.replaces}</strong></span>}
          {mod.problem ? <span className="mod-warn">{mod.problem}</span> : mod.note && <span className="prose">{mod.note}</span>}
          {mod.conflicts.length > 0 && <span className="mod-warn">Replaces the same files as {mod.conflicts.join(', ')}, which is higher and wins.</span>}
        </div>
        <div className="row-actions mod-actions">
          {removing ? (
            <>
              <button className="ghost mid danger" onClick={() => run('remove', mod.id).then(() => say('Mod deleted'))}>Delete</button>
              <button className="ghost mid" onClick={() => setRemoving(false)}>Keep it</button>
            </>
          ) : (
            <>
              {mod.chooses && <button className="ghost mid" aria-expanded={choosing} onClick={() => setChoosing(!choosing)}>{mod.choice ? 'Change…' : 'Replaces…'}</button>}
              <button className="ghost mid mod-icon up" disabled={first} onClick={() => run('up', mod.id)} aria-label={`Move ${mod.name} up`}><ChevronIcon /></button>
              <button className="ghost mid mod-icon down" disabled={last} onClick={() => run('down', mod.id)} aria-label={`Move ${mod.name} down`}><ChevronIcon /></button>
              <button className="ghost mid mod-icon" onClick={() => setRemoving(true)} aria-label={`Delete ${mod.name}`}><CloseIcon size={16} /></button>
              {!mod.problem && toggle({
                on: mod.on,
                onToggle: () => { if (mod.chooses && !mod.choice) setChoosing(true); else run(mod.on ? 'off' : 'on', mod.id); },
                label: `Use ${mod.name}`,
              })}
            </>
          )}
        </div>
      </div>
      {choosing && <Replaces mod={mod} details={details} onChoose={(key) => run('choose', mod.id, key).then(() => setChoosing(false))} />}
    </div>
  );
}

// Game settings > Mods (docs/23-mods.md): the mods of this copy of the game, in the order that settles which one wins
// when two replace the same file. The copy itself never changes.
export function ModsSection({ state, onState, say, toggle }: {
  state: State;
  onState: (s: State) => void;
  say: (text: string) => void;
  toggle: (props: { on: boolean; onToggle: () => void; label: string }) => ReactElement;
}) {
  const [adding, setAdding] = useState(false);
  const [details, setDetails] = useState<Record<string, ModDetails>>({});
  const items = state.mods?.items ?? [];
  const disc = state.selectedDisc;

  const run: Run = (action, id, value) => api.mhf_mods(action, id, value).then((r) => {
    if (r.state) onState(r.state);
    if (r.error) say(r.error);
    return r;
  });
  const add = (from: 'file' | 'folder') => {
    setAdding(true);
    run(from).then((r) => {
      if (r.added) say(r.added === 1 ? 'Mod added' : `${r.added} mods added`);
      if (r.added) setDetails({}); // one of the same name may have another picture
    }).finally(() => setAdding(false));
  };

  // Pictures and lists of equipment come one mod at a time: they are too much for the launcher's state.
  useEffect(() => setDetails({}), [disc]);
  useEffect(() => {
    const next = items.find((m) => !details[m.id]);
    if (!next) return;
    let live = true;
    api.mhf_mods('details', next.id).then((r) => {
      if (live) setDetails((d) => ({ ...d, [next.id]: r.details ?? { picture: '', choices: [] } }));
    });
    return () => { live = false; };
  }, [items, details]);

  return (
    <>
      <div className="srow">
        <div className="slabel">
          <b>Add mods</b>
          <span className="prose">Weapons, armor and other changes made by players. Your copy of the game is never changed.</span>
          {state.games.find((g) => g.discId === disc)?.achievements && <span className="prose">Achievements are paused while mods are on.</span>}
        </div>
        <div className="row-actions">
          <button className="ghost mid" disabled={adding} onClick={() => add('file')}>{adding ? 'Adding…' : 'Add a file…'}</button>
          <button className="ghost mid" disabled={adding} onClick={() => add('folder')}>Add a folder…</button>
        </div>
      </div>
      {items.map((m, i) => (
        <ModRow key={`${disc}/${m.id}`} mod={m} first={i === 0} last={i === items.length - 1} details={details[m.id]} run={run} say={say} toggle={toggle} />
      ))}
    </>
  );
}
