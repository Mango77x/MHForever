import { useEffect, useRef, useState, type CSSProperties } from 'react';
import { motion } from 'motion/react';
import { api, regionTag, selectedGame, type Game, type SaveImportResult, type SaveScan, type Settings, type State } from './bridge';
import { CopyIcon } from './icons';
import { FdxOptions } from './FdxOptions';
import { FucOptions } from './FucOptions';
import { OnlineSettings } from './OnlineSettings';
import { ModsSection } from './Mods';
import { TexturePackSection } from './TexturePack';
import { ArtCropModal, type ArtKind } from './ImageCrop';
import { getGameArt } from './gameArtCache';
import { anisotropyLevels, frameRates, gameName, hudSizes, renderScales3ds, resolutions, resolutionsPs2, screenLayouts, screenLayoutsWiiu, songPlaces, textureFilters, titleIds, windowScales3ds } from './format';
import { setNavigationPaused } from './gamepad';
import { groupTitles3ds, keyGroups, keyLabel, labelsOf, reservedKeys, reservedKeysOf, type KeyAction } from './keys';
import { anySourcePressed, assignSource, padGroups, padLabel, pressedSource, stickChoices } from './pad';
import { rise } from './rise';
import { ControlsPage } from './ControlsPage';
import { OpenAll, openSection as unfold, Section, Subsection } from './Section';
import { RaLogo, RetroAchievementsSection } from './RetroAchievements';

// The languages every regional disc of the game offers. '' leaves the choice to the game's own language screen, which is
// what the original shows at every start; picking one makes the game boot in that language and answer its screen
// (docs/06-mhfu-module.md).
const languages = [['', 'Ask'], ['en', 'EN'], ['fr', 'FR'], ['de', 'DE'], ['es', 'ES'], ['it', 'IT']] as const;
const languageNames: Record<string, string> = { en: 'English', fr: 'Français', de: 'Deutsch', es: 'Español', it: 'Italiano' };

type Props = {
  state: State;
  onChange: (s: Partial<Settings>) => void;
  onGameArt: (discId: string, kind: ArtKind, dataUrl: string) => void;
  padMode: boolean;
  onPseudonym: (name: string) => void;
  onCopyCode: () => void;
  onChangeCopy: () => void;
  onRemoveCopy: (id: string) => void;
  onLocateExecutable: () => void;
};

const graphicsChoices = [{ id: 'auto', label: 'Automatic' }, { id: 'high', label: 'High performance' }, { id: 'low', label: 'Power saving' }] as const;
function graphicsCardHelp(choice: Settings['graphicsCard'], cards: string[]): string {
  if (choice === 'high') return `${cards[0]}, in every game.`;
  if (choice === 'low') return `${cards[cards.length - 1]}, in every game. Saves battery on a laptop.`;
  return 'The faster one, unless Windows has its own setting for the game.';
}

function Toggle({ on, onToggle, label }: { on: boolean; onToggle: () => void; label: string }) {
  return <button className={'tog' + (on ? ' on' : '')} onClick={onToggle} role="switch" aria-checked={on} aria-label={label} />;
}

function Volume({ id, label, value, onCommit }: { id: string; label: string; value: number; onCommit: (v: number) => void }) {
  const [v, setV] = useState(value);
  useEffect(() => setV(value), [value]);
  return (
    <div className="srow">
      <label htmlFor={id} className="slabel" style={{ flex: '0 0 160px' }}><b>{label}</b></label>
      <div className="slider">
        <input
          id={id}
          className="rng"
          type="range"
          min={0}
          max={100}
          value={v}
          style={{ ['--v' as string]: `${v}%` }}
          onChange={(e) => { const n = Number(e.target.value); setV(n); onCommit(n); }}
        />
        <output htmlFor={id}>{v}</output>
      </div>
    </div>
  );
}

const weaponTrees = ['Off', 'Discovered only', 'Show all']; // the setting is the place in this list

// A numeric setting with its unit and help line.
function NumericSlider({ id, label, help, min, max, step, value, onCommit, unit = '%' }: {
  unit?: string;
  id: string; label: string; help: string; min: number; max: number; step: number; value: number; onCommit: (v: number) => void;
}) {
  const [v, setV] = useState(value);
  useEffect(() => setV(value), [value]);
  return (
    <div className="srow">
      <label htmlFor={id} className="slabel"><b>{label}</b><span className="prose">{help}</span></label>
      <div className="slider" style={{ flex: '0 1 300px' }}>
        <input
          id={id}
          className="rng"
          type="range"
          min={min}
          max={max}
          step={step}
          value={v}
          style={{ ['--v' as string]: `${((v - min) / (max - min)) * 100}%` }}
          onChange={(e) => { const n = Number(e.target.value); setV(n); onCommit(n); }}
        />
        <output htmlFor={id} style={{ width: unit === '%' ? 52 : 82 }}>{v}{unit}</output>
      </div>
    </div>
  );
}

// Bringing in saves made by a PSP or PPSSPP: choose the folder, see what was found, confirm.
// Where a copy of the game keeps its saves: its own folder inside the saves folder (launcher install::game_saves_dir).
function copySavesPath(folder: string, discId: string, ...rest: string[]): string {
  const sep = folder.includes('\\') ? '\\' : '/';
  return [folder.replace(/[\\/]+$/, ''), discId, ...rest].join(sep);
}

function ImportSaves({ gameId }: { gameId: string | undefined }) {
  const [scan, setScan] = useState<SaveScan | null>(null);
  const [done, setDone] = useState<SaveImportResult | null>(null);
  const [busy, setBusy] = useState(false);
  const choose = async () => {
    if (!gameId || busy) return;
    setBusy(true);
    setDone(null);
    try {
      const r = await api.mhf_scanSaves(gameId);
      if (r.picked || r.error) setScan(r);
    } finally {
      setBusy(false);
    }
  };
  const apply = async () => {
    setBusy(true);
    try {
      setDone(await api.mhf_importSaves());
      setScan(null);
    } finally {
      setBusy(false);
    }
  };
  const found = scan?.found ?? [];
  const replaces = found.some((f) => f.exists);
  return (
    <>
      <div className="srow">
        <div className="slabel">
          <b>Import saves</b>
          <span className="prose">Imports saves from a PSP memory stick or from PPSSPP. Select the SAVEDATA folder or the memory stick folder. Only saves from the same version of the game are supported.</span>
        </div>
        <button className="ghost mid" onClick={choose} disabled={!gameId || busy}>Choose folder…</button>
      </div>
      {scan && (
        <div className="srow" style={{ flexDirection: 'column', alignItems: 'stretch', gap: 10 }}>
          {scan.error && <span className="muted">{scan.error}</span>}
          {found.length === 0 && !scan.error && <span className="muted">{scan.note}</span>}
          {found.map((f) => (
            <div key={f.folder} className="slabel">
              <b>{f.title || 'Game data'} <span style={{ opacity: 0.6 }}>({f.folder})</span></b>
              <span>{f.exists ? 'Replaces your current save. A backup is kept.' : 'New save.'}</span>
            </div>
          ))}
          {found.length > 0 && (
            <div className="row-wrap" style={{ gap: 10 }}>
              <button className={replaces ? 'ghost mid danger' : 'ghost mid'} onClick={apply} disabled={busy}>
                {found.length === 1 ? 'Import this save' : `Import ${found.length} saves`}
              </button>
              <button className="ghost mid" onClick={() => setScan(null)} disabled={busy}>Cancel</button>
            </div>
          )}
        </div>
      )}
      {done && (
        <div className="srow">
          <div className="slabel">
            <b>{done.error ? 'The import did not finish' : done.imported === 1 ? 'Save imported' : `${done.imported} saves imported`}</b>
            <span>
              {done.error || 'Load it from the game after pressing Play.'}
              {done.backup && ` Previous save backed up to ${done.backup}.`}
            </span>
          </div>
        </div>
      )}
    </>
  );
}

// Android: uninstalling the app deletes its files, so the saves can be copied out (Import saves brings them back).
function ExportSaves({ gameId }: { gameId: string | undefined }) {
  const [note, setNote] = useState('');
  const [busy, setBusy] = useState(false);
  const copyOut = async () => {
    if (!gameId || busy) return;
    setBusy(true);
    setNote('');
    try {
      const r = await api.mhf_exportSaves(gameId);
      setNote(r.error || (r.picked ? 'Saves copied.' : ''));
    } finally {
      setBusy(false);
    }
  };
  return (
    <div className="srow">
      <div className="slabel">
        <b>Back up saves</b>
        <span className="prose">{note || 'Copies your saves to a folder of your device. Uninstalling MHForever deletes its saves.'}</span>
      </div>
      <button className="ghost mid" onClick={copyOut} disabled={!gameId || busy}>Choose folder…</button>
    </div>
  );
}

// Android: the last game's log is in a folder only the app can open, so it is handed to another app (Discord, mail).
function ShareLog() {
  const [error, setError] = useState('');
  const [busy, setBusy] = useState(false);
  const share = async () => {
    if (busy) return;
    setBusy(true);
    try {
      setError((await api.mhf_shareLog()).error ?? '');
    } finally {
      setBusy(false);
    }
  };
  return (
    <div className="srow">
      <div className="slabel">
        <b>Game log</b>
        <span className="prose">{error || 'The log of the last game you played, with your device model. Attach it to a bug report.'}</span>
      </div>
      <button className="ghost mid" onClick={share} disabled={busy}>Share…</button>
    </div>
  );
}

// Keyboard bindings: click a key and press the one you want. Two buttons can never share a key (the other one takes
// the key this one had), Backspace leaves a button without a key, Esc cancels (docs/07-launcher-ux.md section 5).
function KeyboardControls({ keys, defaults, onChange, platform = 'psp' }: {
  keys: Record<string, string>;
  defaults: Record<string, string>;
  onChange: (s: Partial<Settings>) => void;
  platform?: string; // the game's
}) {
  const is3ds = platform === '3ds', reserved = reservedKeysOf[platform] ?? reservedKeys;
  const buttonName = (action: KeyAction) => labelsOf[platform]?.[action.id] ?? action.label;
  const [capturing, setCapturing] = useState<string | null>(null);
  const [notice, setNotice] = useState('');
  const latest = useRef({ keys, onChange });
  latest.current = { keys, onChange };

  useEffect(() => {
    if (!capturing) return;
    setNavigationPaused(true); // the keys being recorded must not move the launcher around
    const record = (e: KeyboardEvent) => {
      e.preventDefault();
      e.stopImmediatePropagation();
      if (e.repeat) return;
      const action = capturing;
      if (e.code === 'Escape') {
        setCapturing(null);
        return;
      }
      if (reserved[e.code]) {
        setNotice(`${keyLabel(e.code)} is kept by the game: ${reserved[e.code]} Press another key, or Esc to cancel.`);
        return;
      }
      assign(action, e.code);
    };
    // A mouse button binds like a key (Mouse1 left, Mouse2 right, Mouse3 middle, Mouse4 and Mouse5 the side buttons).
    const mouseCodes = ['Mouse1', 'Mouse3', 'Mouse2', 'Mouse4', 'Mouse5']; // by MouseEvent.button
    const click = (e: MouseEvent) => {
      const code = mouseCodes[e.button];
      if (!code) return;
      e.preventDefault();
      e.stopImmediatePropagation();
      if (reserved[code]) {
        setNotice(`${keyLabel(code)} is kept by the game: ${reserved[code]} Press another key, or Esc to cancel.`);
        return;
      }
      assign(capturing as string, code);
    };
    const swallow = (e: MouseEvent) => { e.preventDefault(); e.stopImmediatePropagation(); }; // no menu, no "back"
    const assign = (action: string, code: string) => {
      setNotice('');
      const next = { ...latest.current.keys };
      const previous = next[action] ?? '';
      if (code !== 'Backspace' && code !== 'Delete') {
        for (const [other, value] of Object.entries(next)) {
          if (other !== action && value === code) next[other] = previous;
        }
        next[action] = code;
      } else {
        next[action] = '';
      }
      latest.current.onChange({ keys: next });
      setCapturing(null);
    };
    window.addEventListener('keydown', record, true);
    // After the click that started listening, so that click does not bind itself.
    const listen = window.setTimeout(() => {
      window.addEventListener('mousedown', click, true);
      window.addEventListener('mouseup', swallow, true);
      window.addEventListener('auxclick', swallow, true);
      window.addEventListener('contextmenu', swallow, true);
    }, 0);
    return () => {
      window.clearTimeout(listen);
      window.removeEventListener('mousedown', click, true);
      window.removeEventListener('mouseup', swallow, true);
      window.removeEventListener('auxclick', swallow, true);
      window.removeEventListener('contextmenu', swallow, true);
      window.removeEventListener('keydown', record, true);
      setNavigationPaused(false);
    };
  }, [capturing, reserved]);

  return (
    <>
      <div className="srow">
        <div className="slabel">
          <b>Keyboard</b>
          <span>Select an action, then press a key. Backspace clears it; Esc cancels.</span>
        </div>
        <button className="ghost mid" onClick={() => { setNotice(''); onChange({ keys: { ...defaults } }); }}>Restore defaults</button>
      </div>
      {notice && (
        <div className="srow">
          <span className="slabel" style={{ color: 'var(--warn)', fontSize: 13 }}>{notice}</span>
        </div>
      )}
      {keyGroups.map((group) => (
        <div className="srow" key={group.title}>
          <div className="slabel"><b>{is3ds ? groupTitles3ds[group.title] ?? group.title : group.title}</b></div>
          <div className="row-wrap" style={{ gap: 8 }}>
            {group.actions.map((action) => {
              const code = keys[action.id] ?? '';
              const listening = capturing === action.id;
              return (
                <button
                  key={action.id}
                  className={'keycap' + (listening ? ' listening' : '') + (code ? '' : ' unset')}
                  aria-label={`${buttonName(action)}: ${listening ? 'press a key' : keyLabel(code)}`}
                  onClick={() => { setNotice(''); setCapturing(listening ? null : action.id); }}
                >
                  <span className="keycap-name">{buttonName(action)}</span>
                  <span className="keycap-key">{listening ? 'Press a key or click…' : keyLabel(code)}</span>
                </button>
              );
            })}
          </div>
        </div>
      ))}
    </>
  );
}

// Controller bindings: click a button and press the one you want on the controller. Two buttons never share a source (the
// other one takes the source this one had), Backspace or Delete on the keyboard leaves a button empty, Esc cancels. The
// controller's own navigation is paused while recording (docs/07-launcher-ux.md section 5).
function PadControls({ pad, defaults, onChange, platform = 'psp' }: {
  pad: Record<string, string>;
  defaults: Record<string, string>;
  onChange: (s: Partial<Settings>) => void;
  platform?: string; // the game's
}) {
  const is3ds = platform === '3ds';
  const [capturing, setCapturing] = useState<string | null>(null);
  const buttonName = (action: KeyAction) => labelsOf[platform]?.[action.id] ?? action.label;
  const [connected, setConnected] = useState(false);
  const latest = useRef({ pad, onChange });
  latest.current = { pad, onChange };

  useEffect(() => {
    const check = () => setConnected(Array.from(navigator.getGamepads ? navigator.getGamepads() : []).some((g) => g && g.connected));
    check();
    window.addEventListener('gamepadconnected', check);
    window.addEventListener('gamepaddisconnected', check);
    return () => {
      window.removeEventListener('gamepadconnected', check);
      window.removeEventListener('gamepaddisconnected', check);
    };
  }, []);

  useEffect(() => {
    if (!capturing) return;
    setNavigationPaused(true);
    let frame = 0;
    let released = !anySourcePressed(); // the press that started the recording must not be the answer
    const poll = () => {
      const pads = navigator.getGamepads ? navigator.getGamepads() : [];
      let pressed: string | null = null;
      for (const g of pads) {
        if (g && g.connected && pressed === null) pressed = pressedSource(g);
      }
      if (pressed === null) released = true;
      else if (released) {
        latest.current.onChange({ pad: assignSource(latest.current.pad, capturing, pressed) });
        setCapturing(null);
        return;
      }
      frame = requestAnimationFrame(poll);
    };
    frame = requestAnimationFrame(poll);
    const key = (e: KeyboardEvent) => {
      if (e.code === 'Escape') {
        e.preventDefault();
        e.stopImmediatePropagation();
        setCapturing(null);
      } else if (e.code === 'Backspace' || e.code === 'Delete') {
        e.preventDefault();
        e.stopImmediatePropagation();
        latest.current.onChange({ pad: { ...latest.current.pad, [capturing]: '' } });
        setCapturing(null);
      }
    };
    window.addEventListener('keydown', key, true);
    return () => {
      cancelAnimationFrame(frame);
      window.removeEventListener('keydown', key, true);
      setNavigationPaused(false);
    };
  }, [capturing]);

  const stick = pad.stick ?? 'left';
  const stickIndex = Math.max(0, stickChoices.findIndex((c) => c.value === stick));
  return (
    <>
      <div className="srow">
        <div className="slabel">
          <b>Controller</b>
          <span>
            {connected
              ? 'Select an action, then press a controller button. Backspace clears it; Esc cancels.'
              : 'No controller detected. Connect a controller and press any button.'}
          </span>
        </div>
        <button className="ghost mid" onClick={() => onChange({ pad: { ...defaults } })}>Restore defaults</button>
      </div>
      {padGroups.map((group) => (
        <div className="srow" key={group.title}>
          <div className="slabel"><b>{is3ds ? groupTitles3ds[group.title] ?? group.title : group.title}</b></div>
          <div className="row-wrap" style={{ gap: 8 }}>
            {group.actions.map((action) => {
              const value = pad[action.id] ?? '';
              const listening = capturing === action.id;
              return (
                <button
                  key={action.id}
                  className={'keycap' + (listening ? ' listening' : '') + (value ? '' : ' unset')}
                  aria-label={`${buttonName(action)}: ${listening ? 'press a button' : padLabel(value)}`}
                  onClick={() => setCapturing(listening ? null : action.id)}
                >
                  <span className="keycap-name">{buttonName(action)}</span>
                  <span className="keycap-key">{listening ? 'Press a button…' : padLabel(value)}</span>
                </button>
              );
            })}
          </div>
        </div>
      ))}
      <div className="srow">
        <div className="slabel"><b>{is3ds ? 'Circle Pad' : 'Analog stick'}</b><span>{is3ds ? 'Stick used as the Circle Pad. The right stick also turns the camera.' : 'Stick used to move the character.'}</span></div>
        <div className="seg wide" role="radiogroup" aria-label="Analog stick" style={{ '--n': stickChoices.length } as CSSProperties}>
          <span className="pill" style={{ transform: `translateX(${stickIndex * 100}%)` }} />
          {stickChoices.map((choice) => (
            <button key={choice.value} className={stick === choice.value ? 'on' : ''} role="radio" aria-checked={stick === choice.value}
              onClick={() => onChange({ pad: { ...pad, stick: choice.value } })}>{choice.label}</button>
          ))}
        </div>
      </div>
    </>
  );
}

function Controls({ keys, pad, keyDefaults, padDefaults, onChange, platform = 'psp' }: {
  keys: Record<string, string>;
  pad: Record<string, string>;
  keyDefaults: Record<string, string>;
  padDefaults: Record<string, string>;
  onChange: (s: Partial<Settings>) => void;
  platform?: string; // the game's
}) {
  const is3ds = platform === '3ds';
  const [device, setDevice] = useState<'keyboard' | 'controller'>('keyboard');
  const options = [['keyboard', 'Keyboard'], ['controller', 'Controller']] as const;
  return (
    <>
      <div className="srow">
        <div className="slabel"><b>Edit the controls of</b><span>Keyboard and controller can be used at the same time.</span></div>
        <div className="seg wide" role="radiogroup" aria-label="Device" style={{ '--n': options.length } as CSSProperties}>
          <span className="pill" style={{ transform: `translateX(${device === 'keyboard' ? 0 : 100}%)` }} />
          {options.map(([id, label]) => (
            <button key={id} className={device === id ? 'on' : ''} role="radio" aria-checked={device === id} onClick={() => setDevice(id)}>{label}</button>
          ))}
        </div>
      </div>
      {is3ds && <div className="srow">
        <div className="slabel"><b>Quest controls</b><span>{device === 'keyboard'
          ? 'Kick: F. Target camera: T.'
          : 'Kick: click the left stick. Target camera: click the right stick.'}</span></div>
      </div>}
      {device === 'keyboard'
        ? <KeyboardControls keys={keys} defaults={keyDefaults} onChange={onChange} platform={platform} />
        : <PadControls pad={pad} defaults={padDefaults} onChange={onChange} platform={platform} />}
    </>
  );
}

export interface ArtFetchStatus {
  running: boolean;
  targetDiscId: string;
  title?: string;
  done?: number;
  total?: number;
  error?: string;
}

export function SettingsPage({ openSection, state, onChange, onGameArt, artFetch, onFetchArt, say, padMode, onPseudonym, onCopyCode, friendCode, onSavesFolder }: Pick<Props, 'state' | 'onChange' | 'onGameArt' | 'padMode' | 'onPseudonym' | 'onCopyCode'> & {
  openSection: '' | 'online' | 'achievements'; // the section to open at
  artFetch: ArtFetchStatus;
  onFetchArt: (discId: string, overwrite: boolean) => void;
  say: (text: string) => void;
  friendCode: string;
  onSavesFolder: (backToDefault: boolean) => void;
}) {
  const android = state.platform === 'android'; // no SteamGridDB (curl), the image always kept
  const s = state.settings;
  const savedApiKey = s.steamGridDbApiKey ?? '';
  const [apiKeyDraft, setApiKeyDraft] = useState(savedApiKey);
  const [showApiKey, setShowApiKey] = useState(false);
  const [apiKeyError, setApiKeyError] = useState<string | null>(null);
  useEffect(() => {
    setApiKeyDraft(savedApiKey);
    setApiKeyError(null);
  }, [savedApiKey]);
  const saveApiKey = () => {
    const trimmed = apiKeyDraft.trim();
    if (trimmed.length > 128 || /[\s"\\\x00-\x1f\x7f-\uffff]/.test(trimmed)) {
      setApiKeyError('Use only the characters from your SteamGridDB API key (no spaces or quotes).');
      return;
    }
    setApiKeyError(null);
    setApiKeyDraft(trimmed);
    onChange({ steamGridDbApiKey: trimmed });
    say(trimmed ? 'SteamGridDB API key saved' : 'SteamGridDB API key cleared');
  };
  const clearApiKey = () => {
    setApiKeyDraft('');
    setApiKeyError(null);
    onChange({ steamGridDbApiKey: '' });
    say('SteamGridDB API key cleared');
  };
  const onlineHeading = useRef<HTMLHeadingElement>(null);
  const achievementsHeading = useRef<HTMLHeadingElement>(null);
  useEffect(() => {
    if (openSection) unfold(`app.${openSection}`);
    const heading = openSection === 'online' ? onlineHeading.current : openSection === 'achievements' ? achievementsHeading.current : null;
    heading?.focus({ preventScroll: true });
    heading?.scrollIntoView({ block: 'start' });
  }, [openSection]);
  const [crop, setCrop] = useState<{ game: Game; kind: ArtKind } | null>(null);
  const [cropInitial, setCropInitial] = useState<string | undefined>(undefined);
  const cropTrigger = useRef<HTMLButtonElement | null>(null);
  const focusCropTrigger = () => {
    const el = cropTrigger.current;
    if (!el) return;
    (el as HTMLElement & { focus(o?: { focusVisible?: boolean; preventScroll?: boolean }): void }).focus({ focusVisible: true });
    el.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
  };
  const openCrop = async (game: Game, kind: ArtKind, trigger: HTMLButtonElement) => {
    cropTrigger.current = trigger;
    const version = kind === 'cover' ? game.coverVersion : game.bannerVersion;
    const initial = await getGameArt(game.discId, kind, version);
    setCropInitial(initial);
    setCrop({ game, kind });
  };
  const [name, setName] = useState(state.pseudonym);
  useEffect(() => setName(state.pseudonym), [state.pseudonym]);
  const commitName = () => {
    const clean = name.trim().slice(0, 16);
    if (clean && clean !== state.pseudonym) onPseudonym(clean);
    else setName(state.pseudonym);
  };
  return (
    <section className="settings">
      <motion.div className="page-title" {...rise(0)}>
        <h2>Settings</h2>
        <p>These apply to MHForever and to all your games. Each game has its own video, audio and controls under Game settings.</p>
        <OpenAll />
      </motion.div>

      <Section id="app.profile" title="Profile" delay={0.18}>
        <div className="srow">
          <label htmlFor="pseudonym" className="slabel"><b>Name</b><span>Shown to friends and entered when the game asks for a name.</span></label>
          <input
            id="pseudonym"
            className="text-input"
            value={name}
            maxLength={16}
            onChange={(e) => setName(e.target.value)}
            onBlur={commitName}
            onKeyDown={(e) => { if (e.key === 'Enter') (e.target as HTMLInputElement).blur(); }}
            style={{ width: 240 }}
          />
        </div>
        <div className="srow">
          <div className="slabel"><b>Friend code</b><span>Stored on this system only. Back it up from the profile menu.</span></div>
          <div className="code-box" style={{ minWidth: 300 }}>
            <span className="code">{friendCode}</span>
            <button className="copy" onClick={onCopyCode} aria-label="Copy friend code"><CopyIcon /> Copy</button>
          </div>
        </div>
        {!android && <div className="srow">
          <div className="slabel"><b>Show my game on Discord</b><span>Your Discord profile shows which game you are playing and for how long.</span></div>
          <Toggle on={s.discordPresence ?? true} onToggle={() => onChange({ discordPresence: !(s.discordPresence ?? true) })} label="Show my game on Discord" />
        </div>}
      </Section>
      <Section id="app.achievements" title={<span className="ra-heading"><RaLogo size={17} />RetroAchievements</span>} summary={state.retroAchievements?.signedIn ? state.retroAchievements.displayName || state.retroAchievements.user : 'Not signed in'} headingRef={achievementsHeading} delay={0.19}>
        <RetroAchievementsSection state={state} />
      </Section>
      <Section id="app.online" title="Online" summary={s.adhocServer || 'Off'} headingRef={onlineHeading} delay={0.2}>
        <OnlineSettings server={s.adhocServer ?? ''} onChange={(adhocServer) => onChange({ adhocServer })} />
        <div className="srow">
          <div className="slabel"><b>Share my server and room with friends</b>
            <span>Friends can see where to join you. Turn this off to share your location only when you send an invite. Friends can still see which game you play.</span>
          </div>
          <Toggle label="Share my server and room with friends" on={s.shareFriendLocation ?? true}
            onToggle={() => onChange({ shareFriendLocation: !(s.shareFriendLocation ?? true) })} />
        </div>
      </Section>

      <Section id="app.storage" title="Storage" delay={0.1}>
        {!android && <div className="srow">
          <div className="slabel"><b>Keep a copy of my disc image</b><span>Stores a copy of the disc image in MHForever's folder when a game is added. Requires about 1 GB.</span></div>
          <Toggle on={s.copyImage} onToggle={() => onChange({ copyImage: !s.copyImage })} label="Keep a copy of my disc image" />
        </div>}
        <div className="srow">
          <div className="slabel">
            <b>Saves folder</b>
            <span className="prose">
              Location of your saves. Each copy of the game saves in its own folder inside it (for example
              ULUS10391\PSP\SAVEDATA), shown in its Game settings. Changing it copies those game folders to the new
              folder; existing saves there are kept, and nothing else is copied. It is not a PSP\SAVEDATA folder itself:
              to bring saves from PPSSPP or RetroArch, use Game settings &gt; Saves.
            </span>
            <span className="path">{state.savesFolder}</span>
          </div>
          {!android && <div className="row-actions">
            <button className="ghost mid" onClick={() => onSavesFolder(false)}>Change…</button>
            {state.savesFolderCustom && <button className="ghost mid" onClick={() => onSavesFolder(true)}>Use default</button>}
          </div>}
        </div>
      </Section>
      <Section id="app.artwork" title="Game artwork" delay={0.25}>
        <div className="srow">
          <div className="slabel">
            <b>Use my artwork</b>
            <span className="prose">Shows custom and downloaded covers and banners. Off keeps MHForever's drawn scenery.</span>
          </div>
          <Toggle on={s.useCustomArt ?? true} onToggle={() => onChange({ useCustomArt: !(s.useCustomArt ?? true) })} label="Use my artwork" />
        </div>
        <div className="srow">
          <div className="slabel">
            <b>Show game icons</b>
            <span className="prose">Shows the small icon from your own copy on the Library cards. Off hides it completely.</span>
          </div>
          <Toggle on={s.showGameIcon ?? true} onToggle={() => onChange({ showGameIcon: !(s.showGameIcon ?? true) })} label="Show game icons" />
        </div>
        {!android && <div className="srow">
          <div className="slabel">
            <label htmlFor="sgdb-api-key"><b>SteamGridDB API key</b></label>
            <span className="prose">Optional. Paste your personal key from steamgriddb.com (Preferences &gt; API) to download covers and banners automatically. Stored only on this system.</span>
            {apiKeyError && <span className="prose art-error">{apiKeyError}</span>}
          </div>
          <div className="key-controls">
            <input
              id="sgdb-api-key"
              className="text-input key-input"
              type={showApiKey ? 'text' : 'password'}
              value={apiKeyDraft}
              placeholder="Paste API key…"
              autoComplete="off"
              spellCheck={false}
              onChange={(e) => { setApiKeyDraft(e.target.value); if (apiKeyError) setApiKeyError(null); }}
              onKeyDown={(e) => { if (e.key === 'Enter') saveApiKey(); }}
            />
            <button className="ghost mid" type="button" onClick={() => setShowApiKey((v) => !v)}>{showApiKey ? 'Hide' : 'Show'}</button>
            <button className="ghost mid" type="button" disabled={apiKeyDraft.trim() === savedApiKey} onClick={saveApiKey}>Save</button>
            {savedApiKey && <button className="ghost mid" type="button" onClick={clearApiKey}>Clear</button>}
          </div>
        </div>}
        {!android && <div className="srow">
          <div className="slabel">
            <b>Auto-download artwork</b>
            <span className="prose">Automatically downloads missing covers and banners from SteamGridDB when you add a game. Never replaces artwork you already set.</span>
          </div>
          <Toggle on={s.autoFetchArtwork ?? true} onToggle={() => onChange({ autoFetchArtwork: !(s.autoFetchArtwork ?? true) })} label="Auto-download artwork" />
        </div>}
        <div className="srow" style={{ alignItems: 'flex-start' }}>
          <div className="slabel">
            <b>Your own covers and banners</b>
            <span className="prose">{android
              ? 'Choose a picture for each game. The cover fills the Library card (3:4); the banner fills Home (12:5). Both stay on this device.'
              : 'Choose a picture for each game, or download the top-rated artwork from SteamGridDB. The cover fills the Library card (3:4); the banner fills Home (12:5). Both stay on this system.'}</span>
          </div>
          {!android && <button
            className="ghost mid"
            type="button"
            disabled={state.games.length === 0 || !savedApiKey || artFetch.running}
            onClick={() => onFetchArt('', false)}
          >
            {artFetch.running && !artFetch.targetDiscId ? 'Downloading…' : 'Download artwork'}
          </button>}
        </div>
        {(artFetch.running || artFetch.error) && (
          <div className="notice art-status" role="status">
            {artFetch.running
              ? (artFetch.title
                ? `Downloading artwork for ${gameName({ title: artFetch.title })}${artFetch.total && artFetch.total > 1 ? ` (${artFetch.done ?? 1}/${artFetch.total})` : ''}…`
                : 'Downloading artwork from SteamGridDB…')
              : artFetch.error}
          </div>
        )}
        {state.games.length === 0 ? (
          <div className="empty"><b>No copies yet</b><span>Add a copy in the Library first.</span></div>
        ) : (
          <div className="art-list">
            {state.games.map((game) => (
              <div className="art-row" key={game.discId}>
                <div className="art-game">
                  {game.iconUrl && <img className="art-icon" src={game.iconUrl} alt="" />}
                  <div className="art-name"><b>{gameName(game)}</b><span>{game.region} · {game.discId}</span></div>
                </div>
                <div className="art-actions">
                  {savedApiKey && (
                    <button
                      className="ghost mid"
                      type="button"
                      disabled={artFetch.running}
                      onClick={() => onFetchArt(game.discId, true)}
                    >
                      {artFetch.running && artFetch.targetDiscId === game.discId ? 'Downloading…' : 'Download'}
                    </button>
                  )}
                  <button className="ghost mid" onClick={(e) => { void openCrop(game, 'cover', e.currentTarget); }}>{game.hasCover ? 'Change cover…' : 'Cover…'}</button>
                  <button className="ghost mid" onClick={(e) => { void openCrop(game, 'banner', e.currentTarget); }}>{game.hasBanner ? 'Change banner…' : 'Banner…'}</button>
                </div>
              </div>
            ))}
          </div>
        )}
        {crop && (
          <ArtCropModal
            game={crop.game}
            kind={crop.kind}
            initial={cropInitial}
            padMode={padMode}
            onClose={() => { setCrop(null); setCropInitial(undefined); }}
            onSave={(dataUrl) => { onGameArt(crop.game.discId, crop.kind, dataUrl); setCrop(null); setCropInitial(undefined); }}
            onClosed={focusCropTrigger}
          />
        )}
      </Section>
      <Section id="app.about" title="About" summary={`MHForever ${state.version}`} delay={0.3}>
        <div className="srow">
          <div className="slabel">
            <b>MHForever {state.version}</b>
            <span>Free software under GPL-3.0 or later. Contains no game data and requires your own copy of the game.</span>
          </div>
        </div>
        <div className="srow">
          <div className="slabel">
            <b>Check for updates</b>
            <span className="prose">Checks GitHub for a new release at startup. No other data is sent.</span>
          </div>
          <Toggle on={s.checkUpdates ?? true} onToggle={() => onChange({ checkUpdates: !(s.checkUpdates ?? true) })} label="Check for updates" />
        </div>
        {android && <ShareLog />}
      </Section>
    </section>
  );
}

// The right stick's speeds, under the analog camera's switch.
function CameraSpeeds({ s, onChange }: { s: Settings; onChange: (s: Partial<Settings>) => void }) {
  return (
    <>
      <NumericSlider id="camera-turn-speed" label="Analog camera turn speed" help="Turn speed at full stick deflection. 100% matches the D-pad." min={50} max={200} step={10} value={s.analogCameraTurnSpeed ?? 100} onCommit={(v) => onChange({ analogCameraTurnSpeed: v })} />
      <NumericSlider id="camera-tilt-speed" label="Analog camera tilt speed" help="Tilt speed at full stick deflection." min={50} max={200} step={10} value={s.analogCameraTiltSpeed ?? 100} onCommit={(v) => onChange({ analogCameraTiltSpeed: v })} />
      <NumericSlider id="analog-aim-speed" label="Analog aim speed" help="Aiming speed at full stick deflection. 100% matches the D-pad." min={20} max={200} step={10} value={s.analogAimSpeed ?? 100} onCommit={(v) => onChange({ analogAimSpeed: v })} />
    </>
  );
}

// The saved value is independent of a style's position in the menu.
const damageStyles = [{ name: 'Classic', value: 1 }, { name: 'Modern', value: 0 }] as const;

// The games whose right stick can turn the camera in proportion.
function hasAnalogCamera(state: State): boolean {
  const game = selectedGame(state) ?? state.games[0];
  return !game || (game.platform !== 'ps2' && game.platform !== 'wiiu') || !!state.settings.pspControls;
}

// The controls of the chosen copy, a page of their own: the simple buttons and, for a game with a list of them, its actions.
export function GameControlsPage({ state, onChange, onBack }: Pick<Props, 'state' | 'onChange'> & { onBack: () => void }) {
  const s = state.settings;
  const game = selectedGame(state) ?? state.games[0];
  const is3ds = game?.platform === '3ds', isPs2 = game?.platform === 'ps2', isWiiu = game?.platform === 'wiiu', android = state.platform === 'android';
  const stick = hasAnalogCamera(state), mouse = !((is3ds || isPs2 || isWiiu) && android);
  return (
    <ControlsPage state={state} onChange={onChange} onBack={onBack}
      buttons={<>
        <Controls keys={s.keys ?? {}} pad={s.pad ?? {}} keyDefaults={state.keyDefaults ?? {}} padDefaults={state.padDefaults ?? {}} onChange={onChange} platform={game?.platform} />
        {isPs2 && <div className="srow">
          <div className="slabel"><b>Also</b><span>{android
            ? 'L2, R2, L3 and R3 are on the screen. Drag on the right half of the screen for the right stick. On a controller, the triggers and stick clicks.'
            : 'Z and C are L2 and R2, F and T are L3 and R3, and the numeric keypad is the right stick. Esc opens the menu. On a controller, the triggers and stick clicks.'}</span></div>
        </div>}
        {is3ds && !android && <div className="srow">
          <div className="slabel"><b>Also</b><span>F kicks, T works the target camera, P pauses, Esc opens the menu. Left click touches the touch screen; hold the right button to turn the camera.</span></div>
        </div>}
        {isWiiu && !android && <div className="srow">
          <div className="slabel"><b>Also</b><span>Z and C are ZL and ZR, F and T click the sticks, and the numeric keypad is the right stick. Esc opens the menu. Left click touches the GamePad; hold the right button to turn the camera. On a controller, the triggers and stick clicks.</span></div>
        </div>}
      </>}
      camera={(stick || mouse) && <>
        {stick && <div className="srow">
          <div className="slabel"><b>Analog camera</b><span>The right stick moves the camera and the aim of ranged weapons in proportion to how far it is pushed.</span></div>
          <Toggle on={s.analogCamera ?? false} onToggle={() => onChange({ analogCamera: !(s.analogCamera ?? false) })} label="Analog camera" />
        </div>}
        {stick && s.analogCamera && <CameraSpeeds s={s} onChange={onChange} />}
        {mouse && !is3ds && !isWiiu && <div className="srow"> {/* a 3DS or Wii U game's mouse turns the camera while the right button is held */}
          <div className="slabel"><b>{android ? 'Touch camera' : 'Mouse camera'}</b><span className="prose">{android
            ? 'Drag on the right side of the screen to turn the camera and to aim ranged weapons.'
            : 'The mouse controls the camera and the aim of ranged weapons. Press Esc to release the mouse.'}</span></div>
          <Toggle on={s.mouseCamera ?? false} onToggle={() => onChange({ mouseCamera: !(s.mouseCamera ?? false) })} label={android ? 'Touch camera' : 'Mouse camera'} />
        </div>}
        {mouse && (is3ds || isWiiu || s.mouseCamera) && (
          <NumericSlider id="mouse-camera-speed" label={android ? 'Touch sensitivity' : 'Mouse sensitivity'} help={android ? 'Camera sensitivity to touch.' : 'Camera sensitivity to mouse movement.'} min={25} max={300} step={25} value={s.mouseCameraSpeed ?? 100} onCommit={(v) => onChange({ mouseCameraSpeed: v })} />
        )}
      </>} />
  );
}

export function GameSettingsPage({ state, onChange, onChangeCopy, onRemoveCopy, onLocateExecutable, onState, say, onBack, onControls }: Omit<Props, 'onPseudonym' | 'onCopyCode' | 'onGameArt' | 'padMode'> & {
  onState: (s: State) => void;
  say: (text: string) => void;
  onControls: () => void; // to the page of the controls
  onBack: () => void; // back to Home, with this copy still selected (issue #179)
}) {
  const s = state.settings;
  const game = selectedGame(state) ?? state.games[0];
  const fucomplete = game?.discId === 'ULJM05500-FUC'; // FUComplete's own options apply
  const damageStyleIndex = Math.max(0, damageStyles.findIndex((style) => style.value === s.damageStyle));
  // Freedom Unite's own enhancements (the Enhancements section). Frame
  // interpolation and the HUD scale are the frontend's and work for every PSP game.
  const enhanced = !game || game.id === 'mhfu';
  const damage = game?.id === 'mhfu' || game?.id === 'mhp3';
  const shared = enhanced || game.id === 'mhf1' || game.id === 'mhf2' || game.id === 'mhp3'; // the enhancements these have in common with it
  // A 3DS copy runs on the 3DS runtime: its own video options, and none of the PSP games' audio, controls or language.
  const is3ds = game?.platform === '3ds';
  const mh3u = is3ds && game?.id === 'mh3u';
  const thirty = game?.id === 'mh3u' || game?.id === 'mh3u_wiiu'; // 3 Ultimate, the 3DS's and the Wii U's: 30 fps with others between, or the game's own 60
  const isPs2 = game?.platform === 'ps2'; // on the PS2 runtime, which has its own list too
  const isWiiu = game?.platform === 'wiiu'; // and on the Wii U's
  const isPsp = !is3ds && !isPs2 && !isWiiu;
  const layouts = isWiiu ? screenLayoutsWiiu : screenLayouts, layout = Math.max(0, layouts.findIndex((l) => l.id === (s.screenLayout ?? 'top-corner')));
  const [updating, setUpdating] = useState(false); // the game's update is being checked and its code prepared
  const android = state.platform === 'android';
  // What a folded section says.
  const count = (...on: (boolean | undefined)[]) => { const n = on.filter(Boolean).length; return n ? `${n} of ${on.length} on` : 'All off'; };
  const videoSummary = [
    isWiiu ? `Screens: ${layouts[layout].label.toLowerCase()}` : is3ds ? (s.renderScale ? `${s.renderScale}× resolution` : 'Resolution of the window') : (isPs2 ? resolutionsPs2 : resolutions)[s.scale - 1],
    `${thirty && s.nativeFrameRate ? 60 : is3ds && !thirty ? s.frameCap ?? 60 : s.fps} fps`,
    !isWiiu && s.widescreen && 'Widescreen',
  ].filter(Boolean).join(' · ');
  // The enhancements: what changes how the game is played, in one section with a part for each moment. A game gets the
  // section with its first one.
  const hunting = [s.sharpnessGauge, s.holdToGather, ...(damage ? [s.damageNumbers] : []), ...(enhanced ? [s.gatheringAssistance, s.hornSongs, s.hideHelmet] : [])];
  const village = enhanced ? [s.loadouts, s.questReturn, s.sendAllToBox, s.keyQuests, s.hallChat, s.hallChangeEquipment, s.hallSmithy, s.hallFelyneMeal] : shared ? [s.hallChat] : [];
  const smithy = enhanced ? [!!s.weaponTree, s.smithyBrowse, s.trueWeaponValues] : [];
  const start = [s.skipIntro, s.fastTransitions, s.fastSupplyBox];
  const huntingSummary = count(...hunting), villageSummary = count(...village), startSummary = count(...start);
  const smithySummary = s.weaponTree ? `Weapon tree: ${weaponTrees[s.weaponTree].toLowerCase()}` : count(...smithy);
  const freedomDx = !!game?.discId.includes('-FDX');
  const enhancements = [
    ...(enhanced ? ['game.hunting', 'game.village', 'game.smithy', 'game.start'] : shared ? ['game.hunting', 'game.village', 'game.start'] : []),
    ...(mh3u ? ['game.hunting'] : []),
    ...(freedomDx ? ['game.fdx'] : []),
    ...(fucomplete ? ['game.fuc'] : []),
  ];
  const enhancementsSummary = mh3u ? count(s.removeMh3uDefenseBonus) : count(...hunting, ...village, ...smithy, ...start);
  return (
    <section className="settings">
      <motion.div className="page-title" {...rise(0)}>
        <button className="ghost back" onClick={onBack}><span aria-hidden="true">‹</span> Back</button>
        <h2>{game ? `${gameName(game)} (${regionTag(game)})` : 'Game settings'}</h2>
        <p>Saved automatically for this copy of the game. Changes apply the next time the game starts.</p>
        <OpenAll />
      </motion.div>

      <Section id="game.video" title="Video" summary={videoSummary} delay={0.06}>
        {is3ds && <>
          {!android && <div className="srow">
            <div className="slabel"><b>Window size</b><span>The size the window opens at, times the 3DS's.</span></div>
            <div className="seg wide" role="radiogroup" aria-label="Window size" style={{ '--n': windowScales3ds.length } as CSSProperties}>
              <span className="pill" style={{ transform: `translateX(${Math.max(0, windowScales3ds.indexOf(s.scale)) * 100}%)` }} />
              {windowScales3ds.map((n) => (
                <button key={n} className={s.scale === n ? 'on' : ''} role="radio" aria-checked={s.scale === n} onClick={() => onChange({ scale: n })}>{n}×</button>
              ))}
            </div>
          </div>}
          <div className="srow">
            <div className="slabel"><b>Internal resolution</b><span>{s.renderScale ? `${400 * s.renderScale} × ${240 * s.renderScale} for the top screen. Lower is faster.` : 'Matches your display. Lower it if the game runs slowly.'}</span></div>
            <div className="seg wide" role="radiogroup" aria-label="Internal resolution" style={{ '--n': renderScales3ds.length } as CSSProperties}>
              <span className="pill" style={{ transform: `translateX(${Math.max(0, renderScales3ds.indexOf(s.renderScale ?? 0)) * 100}%)` }} />
              {renderScales3ds.map((n) => (
                <button key={n} className={(s.renderScale ?? 0) === n ? 'on' : ''} role="radio" aria-checked={(s.renderScale ?? 0) === n} onClick={() => onChange({ renderScale: n })}>{n === 0 ? 'Auto' : `${n}×`}</button>
              ))}
            </div>
          </div>
        </>}
        {(is3ds || isWiiu) && <>
          <div className="srow">
            <div className="slabel"><b>Screens</b><span>{isWiiu ? "Where the GamePad's screen goes." : 'Where the touch screen goes.'}{android ? '' : ' F9 changes it while playing, F10 moves the small screen.'}</span></div>
            <div className="seg wide" role="radiogroup" aria-label="Screens" style={{ '--n': layouts.length } as CSSProperties}>
              <span className="pill" style={{ transform: `translateX(${layout * 100}%)` }} />
              {layouts.map((l, i) => (
                <button key={l.id} className={layout === i ? 'on' : ''} role="radio" aria-checked={layout === i}
                  onClick={() => onChange({ screenLayout: l.id })}>{l.label}</button>
              ))}
            </div>
          </div>
          <NumericSlider id="corner-size" label="Small screen size" help={isWiiu ? 'The screen in the corner.' : 'The small screen and the map and target panels during quests.'} min={50} max={150} step={10}
            value={s.cornerSize ?? 100} onCommit={(v) => onChange({ cornerSize: v })} />
        </>}
        {is3ds && <>
          <div className="srow">
            <div className="slabel"><b>Integer scaling</b><span>Shows the screens at whole multiples of the 3DS's size, so fullscreen is pixel for pixel.</span></div>
            <Toggle on={!!s.integerScale} onToggle={() => onChange({ integerScale: !s.integerScale })} label="Integer scaling" />
          </div>
          <div className="srow">
            <div className="slabel"><b>Screen filter</b><span>{(s.screenFilter ?? 'smooth') === 'sharp' ? 'Sharp pixels, without smoothing.' : 'Smooths the screens as they are fitted to the window.'}</span></div>
            <div className="seg wide" role="radiogroup" aria-label="Screen filter" style={{ '--n': 2 } as CSSProperties}>
              <span className="pill" style={{ transform: `translateX(${(s.screenFilter ?? 'smooth') === 'sharp' ? 100 : 0}%)` }} />
              {(['smooth', 'sharp'] as const).map((f) => (
                <button key={f} className={(s.screenFilter ?? 'smooth') === f ? 'on' : ''} role="radio" aria-checked={(s.screenFilter ?? 'smooth') === f}
                  onClick={() => onChange({ screenFilter: f })}>{f === 'smooth' ? 'Smooth' : 'Sharp'}</button>
              ))}
            </div>
          </div>
        </>}
        {(isPsp || isPs2) && <div className="srow">
          <div className="slabel"><b>Internal resolution</b><span>{(isPs2 ? resolutionsPs2 : resolutions)[s.scale - 1]}{s.scale === 4 ? ' (recommended)' : ''}</span></div>
          <div className="seg wide" role="radiogroup" aria-label="Internal resolution" style={{ '--n': resolutions.length } as CSSProperties}>
            <span className="pill" style={{ transform: `translateX(${(s.scale - 1) * 100}%)` }} />
            {resolutions.map((_, i) => i + 1).map((n) => (
              <button key={n} className={s.scale === n ? 'on' : ''} role="radio" aria-checked={s.scale === n} onClick={() => onChange({ scale: n })}>{n}×</button>
            ))}
          </div>
        </div>}
        {(isPsp || isPs2 || (thirty && !s.nativeFrameRate)) && <div className="srow">
          <div className="slabel"><b>Frame rate</b><span>{s.fps === 30 ? (thirty ? '30 fps.' : 'Original frame rate.') : `${s.fps} fps with interpolated frames.`}</span></div>
          <div className="seg wide" role="radiogroup" aria-label="Frame rate" style={{ '--n': frameRates.length } as CSSProperties}>
            <span className="pill" style={{ transform: `translateX(${Math.max(0, frameRates.indexOf(s.fps)) * 100}%)` }} />
            {frameRates.map((n) => (
              <button key={n} className={s.fps === n ? 'on' : ''} role="radio" aria-checked={s.fps === n} onClick={() => onChange({ fps: n })}>{n}</button>
            ))}
          </div>
        </div>}
        {thirty && <div className="srow">
          <div className="slabel"><b>Native 60 fps</b><span>The game's own 60 fps. Some animations and effects run too fast with it.</span></div>
          <Toggle on={s.nativeFrameRate ?? false} onToggle={() => onChange({ nativeFrameRate: !(s.nativeFrameRate ?? false) })} label="Native 60 fps" />
        </div>}
        {is3ds && !thirty && <div className="srow">
          <div className="slabel"><b>Frame rate</b><span>{(s.frameCap ?? 60) === 30 ? 'At most 30 fps, close to the 3DS.' : 'Up to 60 fps.'}</span></div>
          <div className="seg wide" role="radiogroup" aria-label="Frame rate" style={{ '--n': 2 } as CSSProperties}>
            <span className="pill" style={{ transform: `translateX(${(s.frameCap ?? 60) === 30 ? 0 : 100}%)` }} />
            {[30, 60].map((n) => (
              <button key={n} className={(s.frameCap ?? 60) === n ? 'on' : ''} role="radio" aria-checked={(s.frameCap ?? 60) === n} onClick={() => onChange({ frameCap: n })}>{n}</button>
            ))}
          </div>
        </div>}
        {enhanced && <div className="srow">
          <div className="slabel"><b>FPS counter</b><span>Shows the frames per second in the top right corner of the game.</span></div>
          <Toggle on={s.fpsCounter ?? false} onToggle={() => onChange({ fpsCounter: !(s.fpsCounter ?? false) })} label="FPS counter" />
        </div>}
        {(state.graphicsCards?.length ?? 0) > 1 && <div className="srow">
          <div className="slabel"><b>Graphics card</b><span>{graphicsCardHelp(s.graphicsCard, state.graphicsCards!)}</span></div>
          <div className="seg wide" role="radiogroup" aria-label="Graphics card" style={{ '--n': graphicsChoices.length } as CSSProperties}>
            <span className="pill" style={{ transform: `translateX(${Math.max(0, graphicsChoices.findIndex((c) => c.id === (s.graphicsCard ?? 'auto'))) * 100}%)` }} />
            {graphicsChoices.map((c) => (
              <button key={c.id} className={(s.graphicsCard ?? 'auto') === c.id ? 'on' : ''} role="radio" aria-checked={(s.graphicsCard ?? 'auto') === c.id}
                onClick={() => onChange({ graphicsCard: c.id })}>{c.label}</button>
            ))}
          </div>
        </div>}
        {state.platform !== 'android' && <div className="srow">
          <div className="slabel"><b>Fullscreen</b><span>Starts the game in fullscreen. Press {state.platform === 'macos' ? 'Option+Return' : 'F11 or Alt+Enter'} to switch while playing.</span></div>
          <Toggle on={s.fullscreen} onToggle={() => onChange({ fullscreen: !s.fullscreen })} label="Fullscreen" />
        </div>}
        {!isWiiu && <div className="srow">
          <div className="slabel"><b>Widescreen</b><span>{is3ds ? 'Widens the top screen to 16:9.' : isPs2 ? 'The original game is 4:3. Turn it on for 16:9 or wider screens.' : 'Fills wide windows and screens with a wider view.'}</span></div>
          <Toggle on={!!s.widescreen} onToggle={() => onChange({ widescreen: !s.widescreen })} label="Widescreen" />
        </div>}
        {(isPsp || isPs2) && (() => {
          const filter = s.textureFilter ?? (s.smoothTextures ? 'linear' : 'auto');
          const help = filter === 'linear'
            ? 'Applies bilinear filtering to 3D textures.'
            : filter === 'nearest'
              ? 'Sharp, pixelated textures without smoothing.'
              : "Uses the game's own texture filtering.";
          return (
            <div className="srow">
              <div className="slabel"><b>Texture filtering</b><span>{help}</span></div>
              <div className="seg wide" role="radiogroup" aria-label="Texture filtering" style={{ '--n': textureFilters.length } as CSSProperties}>
                <span className="pill" style={{ transform: `translateX(${Math.max(0, textureFilters.findIndex((f) => f.id === filter)) * 100}%)` }} />
                {textureFilters.map((f) => (
                  <button key={f.id} className={filter === f.id ? 'on' : ''} role="radio" aria-checked={filter === f.id}
                    onClick={() => onChange({ textureFilter: f.id })}>{f.label}</button>
                ))}
              </div>
            </div>
          );
        })()}
        {isPsp && <div className="srow">
          <div className="slabel"><b>Anti-aliasing (SMAA)</b><span>Smooths jagged 3D edges without blurring textures.</span></div>
          <Toggle on={!!s.smaa} onToggle={() => onChange({ smaa: !s.smaa })} label="Anti-aliasing (SMAA)" />
        </div>}
        {isPsp && <div className="srow">
          <div className="slabel">
            <b>Text font</b>
            <span>{s.textFontName ? `${s.textFontName}. Large fonts may overlap.` : 'Default font with HD text. Choose a .ttf or .otf file to use your own.'}</span>
          </div>
          <div className="row-wrap" style={{ gap: 10 }}>
            <button className="ghost mid" onClick={() => api.mhf_textFont('choose').then((r) => {
              onState(r.state);
              if (r.error) say(r.error);
              else if (r.picked) say('Font set');
            })}>Choose…</button>
            {s.textFontName && <button className="ghost mid" onClick={() => api.mhf_textFont('default').then((r) => onState(r.state))}>Default</button>}
          </div>
        </div>}
        {!isPs2 && <div className="srow">
          <div className="slabel">
            <b>HUD scale</b>
            <span>{(s.hudSize ?? 100) === 100 ? 'Original size.' : `Quest HUD at ${s.hudSize}% of its original size.`}</span>
          </div>
          <div className="seg wide" role="radiogroup" aria-label="HUD scale" style={{ '--n': hudSizes.length } as CSSProperties}>
            <span className="pill" style={{ transform: `translateX(${Math.max(0, hudSizes.indexOf(s.hudSize ?? 100)) * 100}%)` }} />
            {hudSizes.map((n) => (
              <button key={n} className={(s.hudSize ?? 100) === n ? 'on' : ''} role="radio" aria-checked={(s.hudSize ?? 100) === n} onClick={() => onChange({ hudSize: n })}>{n}%</button>
            ))}
          </div>
        </div>}
      </Section>
      {enhancements.length > 0 && <Section id="game.enhancements" title="Enhancements" summary={enhancementsSummary} holds={enhancements} delay={0.065}>
        {mh3u && <Subsection id="game.hunting" title="Hunting" summary={count(s.removeMh3uDefenseBonus)}>
          <div className="srow">
            <div className="slabel"><b>Reduce innate defense to 1</b><span>Changes innate defense from 50 to 1 (49 fewer). Armor, skills and item modifiers are unchanged. Restart the game to apply changes.</span></div>
            <Toggle on={s.removeMh3uDefenseBonus ?? false} onToggle={() => onChange({ removeMh3uDefenseBonus: !(s.removeMh3uDefenseBonus ?? false) })} label="Reduce innate defense to 1" />
          </div>
        </Subsection>}
        {shared && <Subsection id="game.hunting" title="Hunting" summary={huntingSummary}>
          {damage && <>
            <div className="srow">
              <div className="slabel"><b>Damage numbers</b><span>Show HP lost per hit during quests.</span></div>
              <Toggle on={s.damageNumbers ?? false} onToggle={() => onChange({ damageNumbers: !s.damageNumbers })} label="Damage numbers" />
            </div>
            {s.damageNumbers && <>
              <div className="srow">
                <div className="slabel"><b>Only my damage</b><span>Hide Felyne hits, other hunters' hits and hits with no confirmed source.</span></div>
                <Toggle on={s.damageOnlyMine ?? false} onToggle={() => onChange({ damageOnlyMine: !s.damageOnlyMine })} label="Only my damage" />
              </div>
              <div className="srow">
                <div className="slabel"><b>Number style</b></div>
                <div className="seg wide" role="radiogroup" aria-label="Number style" style={{ '--n': damageStyles.length } as CSSProperties}>
                  <span className="pill" style={{ transform: `translateX(${damageStyleIndex * 100}%)` }} />
                  {damageStyles.map(({ name, value }, i) => (
                    <button key={name} className={damageStyleIndex === i ? 'on' : ''} role="radio" aria-checked={damageStyleIndex === i}
                      onClick={() => onChange({ damageStyle: value })}>{name}</button>
                  ))}
                </div>
              </div>
              <NumericSlider id="damage-size" label="Number size" help="Scale both styles." min={30} max={300} step={5} value={s.damageSize ?? 100} onCommit={(v) => onChange({ damageSize: v })} />
              <NumericSlider id="damage-duration" label="Duration" help="How long each hit stays visible." unit=" ms" min={400} max={2000} step={100} value={s.damageDuration ?? 900} onCommit={(v) => onChange({ damageDuration: v })} />
              <NumericSlider id="damage-spread" label="Spread" help="Separate nearby hits. At 0 they can overlap." min={0} max={200} step={10} value={s.damageSpread ?? 80} onCommit={(v) => onChange({ damageSpread: v })} />
              {game?.id === 'mhfu' && <div className="srow">
                <div className="slabel"><b>Use the game's damage calculation</b><span>Show what the game works out for each hit. Online, also on monsters that another player's game runs.</span></div>
                <Toggle on={s.damageCalculated ?? false} onToggle={() => onChange({ damageCalculated: !s.damageCalculated })} label="Use the game's damage calculation" />
              </div>}
            </>}
          </>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Gathering assistance</b><span>Shows nearby gathering and carving targets; Circle selects a usable pickaxe or bug net.</span></div>
            <Toggle on={s.gatheringAssistance ?? false} onToggle={() => onChange({ gatheringAssistance: !(s.gatheringAssistance ?? false) })} label="Gathering assistance" />
          </div>}
          <div className="srow">
            <div className="slabel"><b>Hold to gather</b><span>Holding the button keeps gathering, carving or mining until the spot is used up.</span></div>
            <Toggle on={s.holdToGather ?? false} onToggle={() => onChange({ holdToGather: !(s.holdToGather ?? false) })} label="Hold to gather" />
          </div>
          <div className="srow">
            <div className="slabel"><b>Sharpness gauge</b><span>Shows how much of the sharpness colour is left, on the blade, in steps of 5%.</span></div>
            <Toggle on={s.sharpnessGauge ?? false} onToggle={() => onChange({ sharpnessGauge: !(s.sharpnessGauge ?? false) })} label="Sharpness gauge" />
          </div>
          {enhanced && <div className="srow">
            <div className="slabel"><b>Hide helmet</b><span>Shows your hunter's face and hair instead of the helmet. It stays equipped, with its defense and skills. Other players still see it.</span></div>
            <Toggle on={s.hideHelmet ?? false} onToggle={() => onChange({ hideHelmet: !(s.hideHelmet ?? false) })} label="Hide helmet" />
          </div>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Show hunting horn songs</b><span>Displays the hunting horn's songs, the song being played and active effects during quests.</span></div>
            <Toggle on={s.hornSongs ?? false} onToggle={() => onChange({ hornSongs: !(s.hornSongs ?? false) })} label="Show hunting horn songs" />
          </div>}
          {enhanced && s.hornSongs && (
            <div className="srow">
              <div className="slabel"><b>Hunting horn songs position</b><span>{(s.hornSongsPlace ?? '').startsWith('custom:') ? 'Custom position set in game.' : 'Position of the song list. It can also be moved in game from Esc > Enhancements.'}</span></div>
              <div className="seg wide" role="radiogroup" aria-label="Hunting horn songs position" style={{ '--n': songPlaces.length } as CSSProperties}>
                {!(s.hornSongsPlace ?? '').startsWith('custom:') && <span className="pill" style={{ transform: `translateX(${Math.max(0, songPlaces.findIndex((p) => p.id === (s.hornSongsPlace ?? 'next-to-sheet'))) * 100}%)` }} />}
                {songPlaces.map((p) => (
                  <button key={p.id} className={(s.hornSongsPlace ?? 'next-to-sheet') === p.id ? 'on' : ''} role="radio" aria-checked={(s.hornSongsPlace ?? 'next-to-sheet') === p.id} onClick={() => onChange({ hornSongsPlace: p.id })}>{p.label}</button>
                ))}
              </div>
            </div>
          )}
        </Subsection>}
        {shared && <Subsection id="game.village" title="Village and hall" summary={villageSummary}>
          {enhanced && <div className="srow">
            <div className="slabel"><b>Item and equipment sets</b><span>SELECT in an item box's menu: item sets that fill the pouch from the Item Box, and names and five pages for the game's equipment sets.</span></div>
            <Toggle on={s.loadouts ?? false} onToggle={() => onChange({ loadouts: !(s.loadouts ?? false) })} label="Item and equipment sets" />
          </div>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Return from Quest</b><span>Once a solo quest is done, the last entry of the Start menu goes to the rewards without the wait.</span></div>
            <Toggle on={s.questReturn ?? false} onToggle={() => onChange({ questReturn: !(s.questReturn ?? false) })} label="Return from Quest" />
          </div>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Send all to Box</b><span>SELECT on the quest rewards and Pokke Farm results screens sends everything to the Item Box. What it has no room for stays on the screen.</span></div>
            <Toggle on={s.sendAllToBox ?? false} onToggle={() => onChange({ sendAllToBox: !(s.sendAllToBox ?? false) })} label="Send all to Box" />
          </div>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Key quest labels</b><span>The quest counters mark the key quests on their cards, in the game's language.</span></div>
            <Toggle on={s.keyQuests ?? false} onToggle={() => onChange({ keyQuests: !(s.keyQuests ?? false) })} label="Key quest labels" />
          </div>}
          <div className="srow">
            <div className="slabel"><b>Hall chat</b><span>In an online Gathering Hall, the T key writes a message to everyone there; theirs show in the top right corner. Those who do not have it on do not see yours.</span></div>
            <Toggle on={s.hallChat ?? false} onToggle={() => onChange({ hallChat: !(s.hallChat ?? false) })} label="Hall chat" />
          </div>
          {enhanced && <div className="srow">
            <div className="slabel"><b>Change equipment in the hall</b><span>The Gathering Hall's Small Item Box offers Change Equipment, and the other hunters see the change. Everyone in the hall needs it.</span></div>
            <Toggle on={s.hallChangeEquipment ?? false} onToggle={() => onChange({ hallChangeEquipment: !(s.hallChangeEquipment ?? false) })} label="Change equipment in the hall" />
          </div>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Smithy in the hall</b><span>The Felyne sitting in the middle of the Gathering Hall, waiting for its master, is a blacksmith too: talk to it to create and improve weapons and armor, or attach decorations, as in the village. The other hunters see the change when they have this or Change equipment in the hall.</span></div>
            <Toggle on={s.hallSmithy ?? false} onToggle={() => onChange({ hallSmithy: !(s.hallSmithy ?? false) })} label="Smithy in the hall" />
          </div>}
          {enhanced && <div className="srow">
            <div className="slabel"><b>Felyne meal in the hall</b><span>Seated at a Gathering Hall table, Triangle orders a meal from your Felyne Kitchen.</span></div>
            <Toggle on={s.hallFelyneMeal ?? false} onToggle={() => onChange({ hallFelyneMeal: !(s.hallFelyneMeal ?? false) })} label="Felyne meal in the hall" />
          </div>}
        </Subsection>}
        {enhanced && <Subsection id="game.smithy" title="Smithy" summary={smithySummary}>
          <div className="srow">
            <div className="slabel"><b>Show true weapon values</b><span>{fucomplete
              ? "Uses FUComplete's true raw display for attack, element and status."
              : "Displays attack and element without the game's display multipliers."}</span></div>
            <Toggle on={s.trueWeaponValues} onToggle={() => onChange({ trueWeaponValues: !s.trueWeaponValues })} label="Show true weapon values" />
          </div>
          <div className="srow">
            <div className="slabel"><b>Weapon tree</b><span>Create Weapon shows a class's weapon tree and its required materials. In Improve Weapon, choose a weapon from the equipment box to see its tree. Show only the weapons you have discovered, or all of them.</span></div>
            <div className="seg wide" role="radiogroup" aria-label="Smithy: weapon tree" style={{ '--n': weaponTrees.length } as CSSProperties}>
              <span className="pill" style={{ transform: `translateX(${(s.weaponTree ?? 0) * 100}%)` }} />
              {weaponTrees.map((name, n) => (
                <button key={name} className={(s.weaponTree ?? 0) === n ? 'on' : ''} role="radio" aria-checked={(s.weaponTree ?? 0) === n} onClick={() => onChange({ weaponTree: n })}>{name}</button>
              ))}
            </div>
          </div>
          <div className="srow">
            <div className="slabel"><b>Browse with panels open</b><span>Keeps the smithy list scrollable while the materials or Info panel is open.</span></div>
            <Toggle on={s.smithyBrowse ?? false} onToggle={() => onChange({ smithyBrowse: !(s.smithyBrowse ?? false) })} label="Smithy: browse with panels open" />
          </div>
          {s.smithyBrowse && (
            <div className="srow">
              <div className="slabel"><b>Improved layout</b><span>Shows the Info panel beside the item list and its materials.</span></div>
              <Toggle on={s.smithyLayout ?? false} onToggle={() => onChange({ smithyLayout: !(s.smithyLayout ?? false) })} label="Smithy: improved layout" />
            </div>
          )}
        </Subsection>}
        {shared && <Subsection id="game.start" title="Faster start" summary={startSummary}>
          <div className="srow">
            <div className="slabel"><b>Skip intro</b><span>Starts at the title screen, without the startup logos and the opening movie.</span></div>
            <Toggle on={s.skipIntro ?? false} onToggle={() => onChange({ skipIntro: !(s.skipIntro ?? false) })} label="Skip intro" />
          </div>
          <div className="srow">
            <div className="slabel"><b>Fast transitions</b><span>Shortens the black and loading screens in the village, the farm, the offline hall and solo quests.</span></div>
            <Toggle on={s.fastTransitions ?? false} onToggle={() => onChange({ fastTransitions: !(s.fastTransitions ?? false) })} label="Fast transitions" />
          </div>
          <div className="srow">
            <div className="slabel"><b>Fast supply box</b><span>Shortens the delay between items taken from the supply box.</span></div>
            <Toggle on={s.fastSupplyBox ?? false} onToggle={() => onChange({ fastSupplyBox: !(s.fastSupplyBox ?? false) })} label="Fast supply box" />
          </div>
        </Subsection>}
        {freedomDx && <Subsection id="game.fdx" title="Freedom DX">
          <div className="srow">
            <div className="slabel">
              <b>FDXDAT folder</b>
              <span>{state.fdxData
                ? 'In place: its event quests are available.'
                : 'Needed for the event quests. Choose the FDXDAT folder from your Freedom DX download.'}</span>
            </div>
            <button className="ghost mid" onClick={() => api.mhf_fdxData().then((r) => {
              onState(r.state);
              if (r.error) say(r.error);
              else if (r.picked) say('FDXDAT folder copied');
            })}>{state.fdxData ? 'Replace…' : 'Choose…'}</button>
          </div>
          <FdxOptions s={s} onChange={onChange} toggle={(p) => <Toggle {...p} />} />
        </Subsection>}
        {fucomplete && <Subsection id="game.fuc" title="FUComplete">
          <FucOptions s={s} onChange={onChange} toggle={(p) => <Toggle {...p} />} />
        </Subsection>}
      </Section>}
      {game?.update && <Section id="game.update" title="Game update" summary={`Version ${game.version}`} delay={0.07}>
        <div className="srow">
          <div className="slabel">
            <b>{game.update === 'none' ? `Update ${game.updateVersion}` : `Version ${game.version}`}</b>
            <span>{game.update === 'included' ? 'Included in your copy.'
              : game.update === 'added' ? 'The update is in use. Your copy is unchanged, and your saves are backed up before every change.'
              : 'Choose the official update (.cia) from your own 3DS. Your copy is not changed, and your saves are kept.'}</span>
          </div>
          {game.update === 'none' && <button className="ghost mid" disabled={updating} onClick={() => {
            setUpdating(true);
            api.mhf_gameUpdate('add').finally(() => setUpdating(false)).then((r) => {
              onState(r.state);
              if (r.error) say(r.error);
              else if (r.picked) say(`Updated to version ${game.updateVersion}`);
            });
          }}>{updating ? 'Adding…' : 'Add update…'}</button>}
          {game.update === 'added' && <button className="ghost mid" onClick={() => api.mhf_gameUpdate('remove').then((r) => {
            onState(r.state);
            say(r.error ?? 'Update removed');
          })}>Remove update</button>}
        </div>
      </Section>}
      {state.mods?.supported && <Section id="game.mods" title="Mods" summary={state.mods.on ? `${state.mods.on} on` : 'None'} delay={0.07}>
        <ModsSection state={state} onState={onState} say={say} toggle={(p) => <Toggle {...p} />} />
      </Section>}
      {is3ds && game && <Section id="game.textures" title="Texture pack" delay={0.07}>
        <div className="srow">
          <div className="slabel">
            <b>Azahar-format packs</b>
            <span>Place the pack so that its pack.json is in <span className="path">{copySavesPath(state.savesFolder, game.discId, 'textures', titleIds[game.discId] ?? '')}</span></span>
          </div>
        </div>
      </Section>}
      {(isPsp || isPs2) && <Section id="game.textures" title="Texture pack" summary={s.texturePack && s.texturePackEnabled ? 'On' : 'None'} delay={0.07}>
        <TexturePackSection isPs2={isPs2} state={state} onState={onState} say={say} toggle={(p) => <Toggle {...p} />} />
        {s.texturePack && s.texturePackEnabled && (
          <>
            <div className="srow">
              <div className="slabel"><b>Mipmaps</b><span>Smooths distant textures and reduces shimmering.</span></div>
              <Toggle on={s.packMipmaps ?? false} onToggle={() => onChange({ packMipmaps: !(s.packMipmaps ?? false) })} label="Mipmaps" />
            </div>
            <div className="srow">
              <div className="slabel"><b>Anisotropic filtering</b><span>Sharpens textures viewed at an angle.</span></div>
              <div className="seg wide" role="radiogroup" aria-label="Anisotropic filtering" style={{ '--n': anisotropyLevels.length } as CSSProperties}>
                <span className="pill" style={{ transform: `translateX(${Math.max(0, anisotropyLevels.indexOf(s.anisotropy ?? 16)) * 100}%)` }} />
                {anisotropyLevels.map((n) => (
                  <button key={n} className={(s.anisotropy ?? 16) === n ? 'on' : ''} role="radio" aria-checked={(s.anisotropy ?? 16) === n} onClick={() => onChange({ anisotropy: n })}>{n === 1 ? 'Off' : `${n}×`}</button>
                ))}
              </div>
            </div>
          </>
        )}
      </Section>}
      {game?.market !== 'JP' && isPsp && <Section id="game.language" title="Language" summary={s.language ? languageNames[s.language] : 'Asked at every start'} delay={0.07}>
        <div className="srow">
          <div className="slabel">
            <b>Language</b>
            <span>
              {s.language === ''
                ? 'The game asks for a language at every start.'
                : `The game starts in ${languageNames[s.language] ?? s.language}.`}
            </span>
          </div>
          <div className="seg wide" role="radiogroup" aria-label="Language" style={{ '--n': languages.length } as CSSProperties}>
            <span className="pill" style={{ transform: `translateX(${Math.max(0, languages.findIndex(([id]) => id === s.language)) * 100}%)` }} />
            {languages.map(([id, label]) => (
              <button key={id} className={s.language === id ? 'on' : ''} role="radio" aria-checked={s.language === id}
                onClick={() => onChange({ language: id })}>{label}</button>
            ))}
          </div>
        </div>
      </Section>}
      <Section id="game.controls" title="Controls" summary={android ? 'Controller and camera' : 'Keyboard, mouse and controller'}>
        <div className="srow">
          <div className="slabel"><b>{state.actions?.length ? 'Actions and buttons' : 'Buttons'}</b><span>{state.actions?.length
            ? 'Every action of the hunt, the village and the menus, weapon by weapon.'
            : 'The keys and controller buttons of the game.'}{hasAnalogCamera(state) ? ' The camera too.' : ''}</span></div>
          <button className="ghost mid" onClick={onControls}>Edit controls</button>
        </div>
        {isPs2 && <div className="srow">
          <div className="slabel"><b>PSP controls</b><span>Attack with Triangle and Circle. The right stick turns the camera.</span></div>
          <Toggle on={!!s.pspControls} onToggle={() => onChange({ pspControls: !s.pspControls })} label="PSP controls" />
        </div>}
      </Section>
      {!isPsp && <Section id="game.audio" title="Audio" summary={isPsp ? `Music ${s.musicVolume}% · Effects ${s.sfxVolume}%` : `${s.volume ?? 100}%`} delay={0.12}>
        <Volume id="vol-all" label="Volume" value={s.volume ?? 100} onCommit={(v) => onChange({ volume: v })} />
      </Section>}
      {isPsp && <Section id="game.audio" title="Audio" summary={isPsp ? `Music ${s.musicVolume}% · Effects ${s.sfxVolume}%` : `${s.volume ?? 100}%`} delay={0.12}>
        <Volume id="vol-music" label="Music" value={s.musicVolume} onCommit={(v) => onChange({ musicVolume: v })} />
        <Volume id="vol-sfx" label="Sound effects" value={s.sfxVolume} onCommit={(v) => onChange({ sfxVolume: v })} />
      </Section>}
      <Section id="game.saves" title="Saves" delay={0.21}>
        {game && (
          <div className="srow">
            <div className="slabel">
              <b>Saved in</b>
              <span className="path">{!isPsp ? copySavesPath(state.savesFolder, game.savesId ?? game.discId) : copySavesPath(state.savesFolder, game.savesId ?? game.discId, 'PSP', 'SAVEDATA')}</span>
            </div>
          </div>
        )}
        {isPsp && <ImportSaves gameId={game?.supported ? game.id : undefined} />}
        {android && <ExportSaves gameId={game?.supported ? game.id : undefined} />}
      </Section>
      <Section id="game.copy" title="Your copy" summary={game ? regionTag(game) : undefined} delay={0.24}>
        <div className="srow">
          <div className="slabel"><b>Your copy</b><span>{game ? game.isoPath : 'No copy added yet'}</span></div>
          <div className="row-wrap" style={{ gap: 10 }}>
            <button className="ghost mid" onClick={onChangeCopy}>{game ? 'Change' : 'Add my copy'}</button>
            {game && <button className="ghost mid danger" onClick={() => onRemoveCopy(game.discId)}>Remove</button>}
          </div>
        </div>
        {!android && !isPs2 && <div className="srow">
          <div className="slabel">
            <b>{is3ds || isWiiu ? 'Recompiled code (developer build)' : 'Decrypted executable (developer build)'}</b>
            <span>{state.executable.found ? state.executable.path : 'Not found'}</span>
          </div>
          <button className="ghost mid" onClick={onLocateExecutable}>Locate</button>
        </div>}
      </Section>
    </section>
  );
}
