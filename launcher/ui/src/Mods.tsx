import { useEffect, useState, type CSSProperties, type ReactElement } from 'react';
import { api, type ModDetails, type ModItem, type ModOption, type State } from './bridge';
import { ChevronIcon, CloseIcon } from './icons';

type Toggle = (props: { on: boolean; onToggle: () => void; label: string }) => ReactElement;
type Run = (action: Parameters<typeof api.mhf_mods>[0], id?: string, value?: string, to?: string) => ReturnType<typeof api.mhf_mods>;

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

// A number is saved when the slider is let go or rests, not at every step.
function NumberOption({ id, option, onSet }: { id: string; option: ModOption; onSet: (value: string) => void }) {
  const [value, setValue] = useState(option.value);
  useEffect(() => setValue(option.value), [option.value]);
  useEffect(() => {
    if (Number(value) === Number(option.value)) return;
    const wait = setTimeout(() => onSet(value), 250);
    return () => clearTimeout(wait);
  }, [value]);
  const min = Number(option.min), max = Number(option.max);
  return (
    <div className="slider">
      <input
        id={id} className="rng" type="range" min={option.min} max={option.max} step={option.step} value={value}
        style={{ ['--v' as string]: `${((Number(value) - min) / (max - min)) * 100}%` }}
        onChange={(e) => setValue(Number(e.target.value).toFixed(option.decimals ?? 0))}
      />
      <output htmlFor={id}>{value}{option.unit}</output>
    </div>
  );
}

function ModOptions({ mod, run, toggle }: { mod: ModItem; run: Run; toggle: Toggle }) {
  const on = (name: string): boolean => {
    const above = mod.options.find((o) => o.name === name);
    return !above || (above.value !== '0' && (!above.shownWith || on(above.shownWith)));
  };
  return (
    <div className="mod-options">
      {mod.options.filter((o) => !o.shownWith || on(o.shownWith)).map((o) => {
        const set = (value: string) => run('option', mod.id, o.name, value);
        const id = `mod-${mod.id}-${o.name}`;
        return (
          <div className="srow" key={o.name}>
            <label className="slabel" htmlFor={o.type === 'switch' ? undefined : id}><b>{o.label}</b>{o.detail && <span className="prose">{o.detail}</span>}</label>
            {o.type === 'switch' && toggle({ on: o.value !== '0', onToggle: () => set(o.value === '0' ? '1' : '0'), label: o.label })}
            {o.type === 'number' && <NumberOption id={id} option={o} onSet={set} />}
            {o.type === 'choice' && (o.choices.length > 4 ? (
              <select id={id} className="text-input" value={o.value} onChange={(e) => set(e.target.value)}>
                {o.choices.map((c, i) => <option key={i} value={String(i)}>{c}</option>)}
              </select>
            ) : (
              <div id={id} className="seg wide" role="radiogroup" aria-label={o.label} style={{ '--n': o.choices.length } as CSSProperties}>
                <span className="pill" style={{ transform: `translateX(${Number(o.value) * 100}%)` }} />
                {o.choices.map((c, i) => (
                  <button key={i} className={o.value === String(i) ? 'on' : ''} role="radio" aria-checked={o.value === String(i)} onClick={() => set(String(i))}>{c}</button>
                ))}
              </div>
            ))}
          </div>
        );
      })}
      <div className="srow">
        <div className="slabel"><span className="prose">Used the next time the game starts. While playing, change them in the in-game menu.</span></div>
        <button className="ghost mid" disabled={!mod.options.some((o) => o.changed)} onClick={() => run('defaults', mod.id)}>Restore defaults</button>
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
  toggle: Toggle;
}) {
  const [choosing, setChoosing] = useState(false);
  const [setting, setSetting] = useState(false);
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
              {!mod.problem && mod.options.length > 0 && <button className="ghost mid" aria-expanded={setting} onClick={() => setSetting(!setting)}>Options</button>}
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
      {setting && mod.options.length > 0 && <ModOptions mod={mod} run={run} toggle={toggle} />}
    </div>
  );
}

// Game settings > Mods (docs/23-mods.md): the mods of this copy of the game, in the order that settles which one wins
// when two replace the same file. The copy itself never changes.
export function ModsSection({ state, onState, say, toggle }: {
  state: State;
  onState: (s: State) => void;
  say: (text: string) => void;
  toggle: Toggle;
}) {
  const [adding, setAdding] = useState(false);
  const [details, setDetails] = useState<Record<string, ModDetails>>({});
  const items = state.mods?.items ?? [];
  const disc = state.selectedDisc;

  const run: Run = (action, id, value, to) => api.mhf_mods(action, id, value, to).then((r) => {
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
