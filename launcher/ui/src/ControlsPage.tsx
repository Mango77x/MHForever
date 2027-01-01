import { useEffect, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import { motion } from 'motion/react';
import {
  bindingsOf, clash, copyWeapon, deviceOf, format, keyboardLayout, layoutOf, modes, sameInputs, setBindings, simpleBinding, taken, touchButton,
  type ActionMap, type Binding, type Device,
} from './actions';
import { regionTag, selectedGame, type GameAction, type Settings, type State } from './bridge';
import { gameName } from './format';
import { setNavigationPaused } from './gamepad';
import { keyLabel, labelsWiiu, reservedKeys } from './keys';
import { sourceLabel, pressedSources } from './pad';
import { rise } from './rise';

// Settings → Controls of a game with a list of actions: every action, weapon by weapon, with as many keys and controller
// buttons as the player wants (docs/07-launcher-ux.md section 5). The first tab is the simple mapping of the pad's buttons.

const tabNames: Record<string, string> = {
  buttons: 'Buttons', hunt: 'Hunting', weapon: 'Weapons', items: 'Items', camera: 'Camera', village: 'Village', menu: 'Menus',
};
const padButtons: Record<string, string> = {
  south: 'Cross', east: 'Circle', west: 'Square', north: 'Triangle', left_shoulder: 'L', right_shoulder: 'R', start: 'Start', select: 'Select',
  up: 'D-pad up', down: 'D-pad down', left: 'D-pad left', right: 'D-pad right',
  stick_up: 'Stick up', stick_down: 'Stick down', stick_left: 'Stick left', stick_right: 'Stick right',
  right_up: 'Right stick up', right_down: 'Right stick down', right_left: 'Right stick left', right_right: 'Right stick right',
  l2: 'L2', r2: 'R2', l3: 'L3', r3: 'R3', kick: 'Kick panel', target: 'Target panel',
};
const padButtonsPs2: Record<string, string> = { left_shoulder: 'L1', right_shoulder: 'R1' };
const padButtons3ds: Record<string, string> = {
  south: 'B', east: 'A', west: 'Y', north: 'X', stick_up: 'Circle Pad up', stick_down: 'Circle Pad down', stick_left: 'Circle Pad left', stick_right: 'Circle Pad right',
};
const padButtonsWiiu: Record<string, string> = { ...labelsWiiu, l2: 'ZL', r2: 'ZR' };
const padButtonsOf: Record<string, Record<string, string>> = { '3ds': padButtons3ds, ps2: padButtonsPs2, wiiu: padButtonsWiiu };

const arrows: Record<string, string> = { stick_up: '↑', stick_down: '↓', stick_left: '←', stick_right: '→' };
function inputLabel(input: string): string {
  if (input.startsWith('pad.')) return sourceLabel(input.slice(4));
  const [stick, way] = input.split('.');
  return way ? `${stick === 'left' ? 'Left' : 'Right'} stick ${arrows[way]}` : keyLabel(input);
}
const inputsLabel = (inputs: string[]) => inputs.map(inputLabel).join(' + ');

// Records what the player presses: everything held together counts, and letting go of any of it ends the recording.
function useCapture(device: Device | null, done: (inputs: string[] | null) => void, say: (text: string) => void) {
  const latest = useRef({ done, say });
  latest.current = { done, say };
  useEffect(() => {
    if (!device) return;
    setNavigationPaused(true);
    const held: string[] = [];
    const stop = (inputs: string[] | null) => latest.current.done(inputs);
    const swallow = (e: Event) => { e.preventDefault(); e.stopImmediatePropagation(); };
    const keydown = (e: KeyboardEvent) => {
      swallow(e);
      if (e.code === 'Escape') return stop(null);
      if (device === 'pad' || e.repeat || !e.code) return;
      if (reservedKeys[e.code]) return latest.current.say(`${keyLabel(e.code)} is kept by the game: ${reservedKeys[e.code]}`);
      if (!held.includes(e.code) && held.length < 4) held.push(e.code);
    };
    const keyup = (e: KeyboardEvent) => {
      swallow(e);
      if (held.includes(e.code)) stop([...held]);
    };
    const mouse = ['Mouse1', 'Mouse3', 'Mouse2', 'Mouse4', 'Mouse5']; // by MouseEvent.button
    const mousedown = (e: MouseEvent) => {
      swallow(e);
      if (device === 'pad') return stop(null);
      const code = mouse[e.button];
      if (code && !held.includes(code) && held.length < 4) held.push(code);
    };
    const mouseup = (e: MouseEvent) => {
      swallow(e);
      if (held.includes(mouse[e.button])) stop([...held]);
    };
    const wheel = (e: WheelEvent) => {
      swallow(e);
      if (device === 'keys' && e.deltaY !== 0) stop([...held, e.deltaY < 0 ? 'WheelUp' : 'WheelDown']);
    };
    const on = { capture: true, passive: false } as const;
    window.addEventListener('keydown', keydown, on);
    window.addEventListener('keyup', keyup, on);
    let frame = 0;
    // After the click that started it, so that it does not record itself.
    const listen = window.setTimeout(() => {
      window.addEventListener('mousedown', mousedown, on);
      window.addEventListener('mouseup', mouseup, on);
      window.addEventListener('wheel', wheel, on);
      for (const name of ['click', 'auxclick', 'contextmenu']) window.addEventListener(name, swallow, on);
    }, 0);
    if (device === 'pad') {
      let ready = pressedSources().length === 0; // the press that started it must not be the answer
      const poll = () => {
        const now = pressedSources();
        if (!ready) ready = now.length === 0;
        else if (held.length > 0 && !held.every((h) => now.includes(h.slice(4)))) return stop([...held]);
        else for (const source of now) if (!held.includes(`pad.${source}`) && held.length < 4) held.push(`pad.${source}`);
        frame = requestAnimationFrame(poll);
      };
      frame = requestAnimationFrame(poll);
    }
    return () => {
      window.clearTimeout(listen);
      cancelAnimationFrame(frame);
      window.removeEventListener('keydown', keydown, on);
      window.removeEventListener('keyup', keyup, on);
      window.removeEventListener('mousedown', mousedown, on);
      window.removeEventListener('mouseup', mouseup, on);
      window.removeEventListener('wheel', wheel, on);
      // The click that comes after the button is let go belongs to the recording too.
      window.setTimeout(() => {
        for (const name of ['click', 'auxclick', 'contextmenu']) window.removeEventListener(name, swallow, on);
        setNavigationPaused(false);
      }, 60);
    };
  }, [device]);
}

export function ControlsPage({ state, onChange, onBack, buttons, camera }: {
  state: State;
  onChange: (s: Partial<Settings>) => void;
  onBack: () => void;
  buttons: ReactNode; // the simple mapping
  camera: ReactNode;  // the analog camera and the mouse
}) {
  const s = state.settings;
  const game = selectedGame(state) ?? state.games[0];
  const android = state.platform === 'android';
  const actions = state.actions ?? [];
  const map: ActionMap = s.actions ?? {};
  const names = { ...padButtons, ...padButtonsOf[game?.platform ?? ''] };
  const [phone, setPhone] = useState<'touch' | 'pad'>('touch'); // Android: what the page is about
  const devices: Device[] = android ? [phone] : ['keys', 'pad'];
  const tabs = ['buttons', ...Object.keys(tabNames).filter((t) => actions.some((a) => a.tab === t) || (t === 'camera' && camera))];
  const [tab, setTab] = useState(actions.length > 0 ? 'hunt' : 'buttons');
  const weapons = [...new Map(actions.filter((a) => a.weapon >= 0).map((a) => [a.weapon, a.group])).entries()];
  const [weapon, setWeapon] = useState(-1);
  const [query, setQuery] = useState('');
  const [copying, setCopying] = useState(false);
  const [listen, setListen] = useState<{ id: string; device: Device } | null>(null);
  const [note, setNote] = useState<{ text: string; warn?: boolean; undo?: Partial<Settings>; free?: { action: GameAction; binding: Binding } } | null>(null);
  const layout = layoutOf(actions, map);
  const search = query.trim().toLowerCase();

  const put = (action: GameAction, list: Binding[]) => onChange({ actions: setBindings(map, action, list) });
  useCapture(listen?.device ?? null, (inputs) => {
    const action = actions.find((a) => a.id === listen?.id);
    setListen(null);
    if (!inputs || !action) return setNote(null);
    const binding: Binding = { inputs, mode: '' };
    const list = bindingsOf(action, map).list;
    if (list.some((b) => sameInputs(b.inputs, inputs))) return setNote({ text: `${inputsLabel(inputs)} is already there.` });
    const other = clash(actions, map, action, binding);
    put(action, [...list, binding]);
    setNote(other
      ? { text: `${inputsLabel(inputs)} is also bound to ${other.label}. It does both.`, warn: true, free: { action: other, binding } }
      : { text: `${inputsLabel(inputs)} added to ${action.label}.` });
  }, (text) => setNote({ text, warn: true }));

  const replaceAll = (change: Partial<Settings>, text: string) => {
    const undo: Partial<Settings> = { actions: map, analogCamera: s.analogCamera ?? false, mouseCamera: s.mouseCamera ?? false };
    onChange(change);
    setNote({ text, undo });
  };

  // Android: whether the action has a button on the screen.
  const onScreen = (action: GameAction) => {
    const { list } = bindingsOf(action, map);
    const on = list.some((b) => deviceOf(b) === 'touch');
    return (
      <div className="binds">
        <button className={'tog' + (on ? ' on' : '')} role="switch" aria-checked={on} aria-label={`${action.label} on the screen`}
          onClick={() => { put(action, on ? list.filter((b) => deviceOf(b) !== 'touch') : [...list, touchButton(action)]); setNote(null); }} />
      </div>
    );
  };

  const chips = (action: GameAction, device: Device) => {
    if (device === 'touch') return onScreen(action);
    const { list, inherited } = bindingsOf(action, map);
    const mine = list.filter((b) => deviceOf(b) === device);
    const simple = simpleBinding(action, device === 'pad' ? s.pad : s.keys, device);
    const simpleWorks = simple && !taken(actions, map, action, simple);
    const listening = listen?.id === action.id && listen.device === device;
    return (
      <div className="binds">
        {simpleWorks && <span className="bind simple" title={action.command ? 'Its usual key' : 'From Buttons'}>{inputsLabel(simple)}</span>}
        {mine.map((b) => {
          const other = clash(actions, map, action, b);
          const mode = modes.find((m) => m.id === b.mode) ?? modes[0];
          const next = modes[(modes.indexOf(mode) + 1) % modes.length];
          return (
            <span key={format([b])} className={'bind' + (inherited ? ' from-all' : '') + (other ? ' both' : '')}>
              <button
                title={other ? `Also bound to ${other.label}` : inherited ? 'From All weapons' : 'Change how it works'}
                aria-label={`${inputsLabel(b.inputs)}, ${mode.label}, for ${action.label}. Change to ${next.label}`}
                onClick={() => {
                  put(action, list.map((x) => (x === b ? { ...x, mode: next.id } : x)));
                  setNote({ text: `${inputsLabel(b.inputs)} works by ${next.id === 'toggle' ? 'turning it on and off' : next.id === 'hold' ? 'holding it' : next.id === 'double' ? 'a double tap' : 'pressing it'}: ${action.label}.` });
                }}
              >{inputsLabel(b.inputs)}{b.mode && <em>{mode.label}</em>}</button>
              <button className="x" aria-label={`Remove ${inputsLabel(b.inputs)} from ${action.label}`}
                onClick={() => { put(action, list.filter((x) => x !== b)); setNote(null); }}>×</button>
            </span>
          );
        })}
        <button className={'bind-add' + (listening ? ' listening' : '')} aria-label={listening ? 'Cancel' : `Add ${device === 'pad' ? 'a controller button' : 'a key'} to ${action.label}`}
          onClick={() => { setNote(null); setListen(listening ? null : { id: action.id, device }); }}>
          {listening ? (device === 'pad' ? 'Press a button' : 'Press a key or click') : '+'}
        </button>
      </div>
    );
  };

  const rows = (list: GameAction[], headings: boolean) => {
    let last = '';
    return (
      <div className={'arows' + (android ? ' one' : '')}>
        <div className="arow head"><span>Action</span>{devices.map((d) => <span key={d}>{d === 'keys' ? 'Keyboard and mouse' : d === 'pad' ? 'Controller' : 'On the screen'}</span>)}</div>
        {list.map((action) => {
          const heading = search ? `${tabNames[action.tab]}${action.tab === 'weapon' ? ` · ${action.group}` : ''}` : action.group;
          const show = headings && heading !== last;
          last = heading;
          const own = action.base && action.id in map && action.base in map;
          return (
            <div key={action.id} className="agroup">
              {show && <h4>{heading}</h4>}
              <div className="arow">
                <div className="aname">
                  <b>{action.label}</b>
                  <span>
                    {!(game?.platform === 'ps2' && s.pspControls && (action.tab === 'weapon' || action.id === 'items.map' || action.id === 'items.chat' || action.simple.some((x) => x.startsWith('right_') && x !== 'right_shoulder'))) && action.simple.map((b) => names[b] ?? b).join(' + ')}
                    {own && <button className="link" onClick={() => { const next = { ...map }; delete next[action.id]; onChange({ actions: next }); setNote(null); }}>Same as All weapons</button>}
                  </span>
                </div>
                {devices.map((d) => <div key={d}>{chips(action, d)}</div>)}
              </div>
            </div>
          );
        })}
        {list.length === 0 && <p className="empty">No action has that name.</p>}
      </div>
    );
  };

  const changed = (w: number) => actions.filter((a) => a.weapon === w && a.id in map && map[a.id] !== a.preset).length;
  const weaponName = weapons.find(([w]) => w === weapon)?.[1] ?? 'All weapons';
  return (
    <section className="settings controls">
      <motion.div className="page-title" {...rise(0)}>
        <button className="ghost back" onClick={onBack}><span aria-hidden="true">‹</span> Back</button>
        <h2>Controls</h2>
        <p>{game ? `${gameName(game)} (${regionTag(game)})` : ''}</p>
      </motion.div>

      {android && actions.length > 0 && (
        <motion.div className="seg" role="radiogroup" aria-label="Controls of" style={{ '--n': 2 } as CSSProperties} {...rise(0.02)}>
          <span className="pill" style={{ transform: `translateX(${phone === 'touch' ? 0 : 100}%)` }} />
          {([['touch', 'Touch'], ['pad', 'Controller']] as const).map(([id, label]) => (
            <button key={id} className={phone === id ? 'on' : ''} role="radio" aria-checked={phone === id} onClick={() => { setPhone(id); setListen(null); setNote(null); }}>{label}</button>
          ))}
        </motion.div>
      )}

      {actions.length > 0 && (
        <motion.div className="ctop" {...rise(0.04)}>
          <input type="search" className="field" placeholder="Find an action" aria-label="Find an action" value={query} onChange={(e) => setQuery(e.target.value)} />
          <span className="grow" />
          {layout === 'custom' && <span className="custom">Your own layout</span>}
          <button className={'ghost' + (layout === 'original' ? ' on' : '')} aria-pressed={layout === 'original'} disabled={layout === 'original'}
            onClick={() => replaceAll({ actions: {} }, 'Only the simple buttons are in use.')}>Original</button>
          {!android && <button className={'ghost' + (layout === 'keyboard' ? ' on' : '')} aria-pressed={layout === 'keyboard'} disabled={layout === 'keyboard'}
            onClick={() => replaceAll(keyboardLayout(actions, map), 'Keyboard and mouse layout in use. The mouse turns the camera.')}>Keyboard and mouse</button>}
        </motion.div>
      )}

      {tabs.length > 1 && <motion.div {...rise(0.06)}>
        <div className="ctabs" role="tablist">
          {tabs.map((t) => (
            <button key={t} role="tab" aria-selected={tab === t && !search} onClick={() => { setTab(t); setQuery(''); setListen(null); setCopying(false); setNote(null); }}>{tabNames[t]}</button>
          ))}
        </div>
      </motion.div>}

      {search ? (
        <motion.div className="glass clist" {...rise(0)}>{rows(actions.filter((a) => `${a.label} ${a.group}`.toLowerCase().includes(search)), true)}</motion.div>
      ) : tab === 'buttons' ? (
        <motion.div className="glass section" {...rise(0.08)}>{android && phone === 'touch' && actions.length > 0 ? (
          <div className="srow">
            <div className="slabel"><b>The game's buttons</b><span className="prose">Move, resize, separate and lock them while you play: open the game's menu and choose Edit touch controls. The actions you put on the screen are moved there too.</span></div>
          </div>
        ) : buttons}</motion.div>
      ) : tab === 'weapon' ? (
        <motion.div className="cweapons" {...rise(0.08)}>
          <div className="wlist">
            {[[-1, 'All weapons'] as [number, string], ...weapons].map(([w, name]) => (
              <button key={w} aria-pressed={weapon === w} onClick={() => { setWeapon(w); setCopying(false); setListen(null); setNote(null); }}>
                <span>{name}</span>{w >= 0 && changed(w) > 0 && <i title="Actions with bindings of their own">{changed(w)}</i>}
              </button>
            ))}
          </div>
          <div className="glass clist">
            <div className="cbar">
              <div>
                <b>{weaponName}</b>
                <span>{weapon < 0 ? 'What every weapon starts from.' : 'In use whenever the hunter carries it.'}</span>
              </div>
              {weapon >= 0 && <button className="ghost" aria-expanded={copying} onClick={() => setCopying(!copying)}>Copy to…</button>}
            </div>
            {copying && (
              <div className="ccopy" role="group" aria-label="Copy to">
                {[[-2, 'Every weapon'] as [number, string], ...weapons.filter(([w]) => w !== weapon)].map(([w, name]) => (
                  <button key={w} className="ghost" onClick={() => {
                    const to = w === -2 ? weapons.map(([x]) => x).filter((x) => x !== weapon) : [w];
                    setCopying(false);
                    replaceAll({ actions: copyWeapon(actions, map, weapon, to) }, `${weaponName} copied to ${w === -2 ? 'every weapon' : name}, for the actions they share.`);
                  }}>{name}</button>
                ))}
              </div>
            )}
            {rows(actions.filter((a) => a.tab === 'weapon' && a.weapon === weapon), false)}
          </div>
        </motion.div>
      ) : (
        <motion.div className="glass clist" {...rise(0.08)}>
          {actions.length > 0 && rows(actions.filter((a) => a.tab === tab), true)}
          {tab === 'camera' && <div className="agroup"><h4>{android ? 'Right stick and touch' : 'Right stick and mouse'}</h4><div className="crows">{camera}</div></div>}
        </motion.div>
      )}

      {actions.length > 0 && (tab !== 'buttons' || search) && (
        <p className={'cnote' + (note?.warn ? ' warn' : '')} aria-live="polite">
          {note?.text ?? (android && phone === 'touch' ? 'An action on the screen has a button of its own, there only while you can use it. Edit touch controls, in the game\'s menu, moves it.' : 'Dashed ones come from Buttons or All weapons. Click one of yours to change it to hold, double tap or on and off. Hold several and let go to bind them together.')}
          {note?.undo && <button className="link" onClick={() => { onChange(note.undo!); setNote(null); }}>Undo</button>}
          {note?.free && <button className="link" onClick={() => {
            const { action, binding } = note.free!;
            onChange({ actions: setBindings(map, action, bindingsOf(action, map).list.filter((b) => !sameInputs(b.inputs, binding.inputs))) });
            setNote(null);
          }}>Remove it from {note.free.action.label}</button>}
        </p>
      )}
    </section>
  );
}
