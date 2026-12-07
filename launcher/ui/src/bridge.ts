// Bridge between the UI and the native launcher (core/launcher/native/bridge.cpp).
//
// The native side binds `mhf_*` functions on `window` (each returns a Promise of JSON) and pushes events by calling
// `window.__mhfEvent(event)`. Opened in a plain browser (`npm run dev`), a simulated backend stands in so the UI can be
// designed without the native host.

export type Verification = 'verified' | 'unverified';
export type TextureFilter = 'auto' | 'linear' | 'nearest';

export interface Game {
  id: string;
  title: string;
  region: string; // or a patched edition's own name (FUComplete)
  market?: string; // EU, US or JP: the disc the copy comes from
  discId: string;
  iconUrl?: string | null; // the player's own ICON0.PNG as a bounded PNG data URL; absent when there is none
  hasCover?: boolean; // a cover file for the Library card exists in the launcher's data folder
  coverVersion?: number; // bumped when the cover changes, so the UI refetches it
  hasBanner?: boolean; // a banner file for Home exists in the launcher's data folder
  bannerVersion?: number; // bumped when the banner changes, so the UI refetches it
  version: string;
  isoPath: string;
  verification: Verification;
  supported: boolean;
  platform?: string; // 'psp' (a disc image) or '3ds' (a cartridge image, started with the 3DS runtime)
}

export interface Settings {
  scale: number; // 1..4
  fullscreen: boolean;
  textureFilter?: TextureFilter; // 'auto' (game default), 'linear' (bilinear 3D), or 'nearest' (pixelated 3D/2D)
  smoothTextures?: boolean; // legacy mirror of textureFilter === 'linear'
  smaa?: boolean; // SMAA 1x anti-aliasing on 3D scenes
  packMipmaps?: boolean; // texture packs: mip levels made for images that ship none (softer at a distance, no shimmer)
  anisotropy?: number; // texture packs: anisotropic filtering, 1 (off), 2, 4, 8 or 16
  widescreen?: boolean; // the 3D fills a window wider than the PSP's screen, 2D keeps its shape
  fps: number; // 30..180, a multiple of 30
  screenLayout?: string; // 3DS: where the two screens go ('top-corner', 'top', 'stacked', 'side', 'bottom-corner')
  cornerSize?: number; // 3DS: the small screen and the quest panels, in percent, 50..150 in steps of 10
  integerScale?: boolean; // 3DS: the screens at whole multiples of the console's size
  screenFilter?: 'smooth' | 'sharp'; // 3DS: how the screens are fitted to the window
  controlsHintSeen?: boolean; // 4U: the kick and target camera notice was shown once
  hudSize?: number; // the quest HUD's size in percent, 50..100 in steps of 10
  trueWeaponValues: boolean; // menus show attack and element without the game's display multipliers
  fastSupplyBox?: boolean; // the supply box takes the next button soon after a take-out
  smithyBrowse?: boolean; // the smithy's lists scroll with the R (materials) or Info panel open
  smithyLayout?: boolean; // and with Info open, Info on the left, the list and its materials on the right
  analogCamera?: boolean; // the right stick turns and tilts the camera by how far it is pushed
  analogCameraTurnSpeed?: number; // and how fast, in percent of a full push: 50..200 in steps of 10
  analogCameraTiltSpeed?: number;
  mouseCamera?: boolean; // with the analog camera: the mouse turns and tilts it too
  mouseCameraSpeed?: number; // its sensitivity in percent: 25..300 in steps of 25
  gatheringAssistance?: boolean; // nearby indicators and automatic gathering tools
  skipIntro?: boolean; // start at the title screen, without the start-up logos and the opening movie
  hornSongs?: boolean; // the hunting horn's songs over the quest HUD
  hornSongsPlace?: string; // and where: 'next-to-sheet', 'top-middle', 'under-names', 'bottom-left', or 'custom:X,Y' (moved in the game)
  // The language the game speaks and reads: 'en', 'fr', 'de', 'es', 'it'; '' keeps the game's own language screen.
  language: string;
  // FUComplete's own options, for FUComplete copies (launcher/native/fuc_config.hpp); its true raw display follows
  // trueWeaponValues.
  fucSaveRegion?: string; // 'ULJM05500', 'ULUS10391' or 'ULES01213': whose saves it loads
  fucDosAudio?: boolean;
  fucFov?: string; // 'default', 'minor', 'moderate' or 'extreme'
  fucCamera?: number; // 1..5, 4 is the game's own
  fucHornTweak?: boolean;
  fucLaoEarlyKill?: boolean;
  fucFullChest?: boolean;
  fucDrinkBuff?: boolean;
  // Freedom DX's own options, for Freedom DX copies (launcher/native/fdx_config.hpp).
  fdxHoldToGather?: boolean;
  fdxTrueRaw?: boolean;
  fdxLaoEarlyKill?: boolean;
  fdxSnsDebuff?: boolean;
  fdxFileReplacer?: boolean;
  fdxFelyneSkills?: boolean;
  fdxDrinkBuff?: boolean;
  fdxInstantSupply?: boolean;
  fdxOfflineTreasure?: boolean;
  fdxDosBonus?: number; // 0 off, 1 blue Poogie outfit, 2 pink
  fdxFov?: number; // 0..255, 95 is the game's own
  fdxCamera?: number; // 1..5, 4 is the game's own
  copyImage: boolean; // keep a copy of the disc image in MHForever's own folder
  useCustomArt?: boolean; // show the cover and banner the player uploaded; off keeps the drawn scenery
  showGameIcon?: boolean; // show the small ICON0 badge on Library cards; off hides it
  musicVolume: number; // 0..100
  sfxVolume: number; // 0..100
  volume?: number; // 3DS: the whole sound, 0..100
  // Which physical key stands for which pad button: UI Events codes ("KeyK", "ArrowLeft"...), '' when unbound.
  keys: Record<string, string>;
  // Which controller button stands for which pad button: SDL gamepad names joined with '+', '' when unbound; `stick` is
  // 'left', 'right' or ''.
  pad: Record<string, string>;
  // The PSP ad hoc server used for online play, "host" or "host:port"; '' keeps the game offline.
  shareFriendLocation?: boolean;
  adhocServer: string;
  // The private room's code ("K7QF29XM"), '' for the public halls (docs/14-rooms-and-friends.md section 3).
  adhocRoom: string;
  checkUpdates: boolean; // ask GitHub for a newer release when the launcher starts
  friendRelays: string[]; // the public Nostr relays friends meet through (wss:// addresses)
  // This copy's texture pack (Game settings > Texture pack): its folder ('' or missing: none), whether the game gets
  // it, and "6124 textures (textures_FU_EU.ini)".
  texturePack?: string;
  texturePackEnabled?: boolean;
  texturePackSummary?: string;
  // This copy's text font: MHForever's copy of a font file the player chose, and its file name (missing: the default,
  // Liberation Sans with the HD text).
  textFont?: string;
  textFontName?: string;
}

// A line of the game's Online tab: a friend and where they are, or an invite from one.
export interface GameFriend {
  kind: 'friend' | 'invite';
  key: string;
  name: string;
  state: 'offline' | 'launcher' | 'playing';
  server: string;
  room: string;
}

// A friend, as the launcher keeps them (docs/14-rooms-and-friends.md section 4.3).
export interface FriendEntry {
  key: string; // their public key (hex)
  name: string;
  added: number; // unix seconds
}

export interface Stats {
  secondsPlayed: number;
  sessions: number;
  lastPlayed: number | null; // unix seconds
}

export interface State {
  version: string;
  platform: string;
  pseudonym: string;
  nostrKey: string; // the secret key of the player's friends identity (hex), derived from the identity seed
  friends: FriendEntry[];
  blocked: string[]; // keys whose friend requests are ignored
  settings: Settings;
  keyDefaults: Record<string, string>; // what "Restore defaults" puts back (Settings → Controls)
  padDefaults: Record<string, string>;
  games: Game[];
  selectedDisc: string; // the copy Home, Settings and Play work on (chosen in the Library)
  stats: Stats;
  executable: { path: string; found: boolean };
  savesFolder: string; // where the saves are kept (Settings > Storage)
  savesFolderCustom: boolean; // the player chose it; false: the default one
  texturePackInstalled: boolean; // the shown copy's texture pack is MHForever's copy of it (removing it deletes it)
  fdxData?: boolean; // the shown copy's saves hold Freedom DX's FDXDAT folder
}

// What a texture pack in a chosen folder holds for the shown copy of the game (Game settings > Texture pack), before
// it is used.
export interface PackReview {
  chosen: string;
  folder: string; // the pack's own folder (KHD's MAIN, PPSSPP's PSP/TEXTURES/<id>...)
  game: string; // the copy's disc id
  label: string; // its region
  ok: boolean;
  error: string;
  ini: string; // the ini it uses for this release
  keys: number;
  images: number;
  missing: number;
  bytes: number;
  warnings: string[];
  installed: boolean; // the copy MHForever already has
}

export interface SaveScan {
  picked: boolean; // false when the player cancelled the folder chooser (or there is no game yet: see `error`)
  error?: string;
  note?: string; // why nothing was found
  found?: { folder: string; title: string; exists: boolean }[];
}

export interface SaveImportResult {
  imported: number;
  backup: string; // where the replaced saves were kept ('' when none was)
  error: string;
}

export type LauncherEvent =
  | { type: 'verify'; phase: 'reading' | 'hashing' | 'preparing' | 'copying'; progress: number; file: string }
  | { type: 'verified'; game: Game }
  | { type: 'verifyFailed'; message: string }
  | { type: 'launch'; phase: 'checking' | 'starting' | 'running' }
  | { type: 'exited'; code: number; seconds: number }
  | { type: 'launchFailed'; message: string }
  | { type: 'state'; state: State }
  | { type: 'gameFriend'; action: 'invite' | 'dismiss'; key: string } // the player's choice in the game's Online tab
  | ({ type: 'update' } & UpdateInfo)
  | { type: 'updateProgress'; phase: 'downloading' | 'verifying' | 'installing'; progress: number }
  | { type: 'updateReady'; version: string }
  | { type: 'updateFailed'; message: string }
  | { type: 'texturePackProgress'; progress: number; file: string }
  | { type: 'texturePackDone' }
  | { type: 'texturePackFailed'; message: string };

// A newer release of MHForever on GitHub.
export interface UpdateInfo {
  version: string;
  page: string;
  size: number; // bytes of the archive for this system
}

type Native = {
  mhf_getState(): Promise<State>;
  mhf_setSettings(settings: Partial<Settings>): Promise<State>;
  mhf_setGameArt(discId: string, kind: 'cover' | 'banner', dataUrl: string): Promise<State>;
  mhf_getGameArt(discId: string, kind: 'cover' | 'banner'): Promise<string>; // the image data URL, empty when there is none
  mhf_setPseudonym(name: string): Promise<State>;
  mhf_addGame(): Promise<{ started: boolean }>;
  mhf_removeGame(id: string): Promise<State>;
  mhf_pickExecutable(): Promise<State>;
  mhf_selectGame(discId: string): Promise<State>;
  mhf_play(id: string): Promise<{ started: boolean }>;
  mhf_copyText(text: string): Promise<boolean>;
  mhf_exportIdentity(): Promise<{ saved: boolean }>;
  mhf_setFriends(friends: FriendEntry[], blocked: string[]): Promise<State>;
  // Who is where, and the invites, for the game's Online tab while it runs.
  mhf_setGameFriends(entries: GameFriend[]): Promise<boolean>;
  mhf_scanSaves(gameId: string): Promise<SaveScan>; // asks for a folder, looks for the saves of that game in it
  mhf_importSaves(): Promise<SaveImportResult>; // imports what the last scan found
  mhf_probeServer(server: string): Promise<number | null>; // milliseconds to connect to an ad hoc server, null when it cannot
  // Chooses a folder for the saves (copying them there), or goes back to the default one with 'default'.
  mhf_updateInfo(): Promise<UpdateInfo | null>; // the newer release the start-up check found, if any
  mhf_installUpdate(): Promise<{ started: boolean }>; // download, check, install and restart (events: updateProgress...)
  mhf_savesFolder(mode: '' | 'default'): Promise<{ picked: boolean; copied?: number; error?: string; state: State }>;
  // Texture packs: 'review' asks for a folder and reviews the pack in it, 'use' uses it where it is, 'copy' copies it
  // into MHForever's folder (events: texturePackProgress, then texturePackDone or texturePackFailed), 'cancel' stops the
  // copy, 'on'/'off' switch it, 'none' forgets it (deleting MHForever's copy).
  mhf_texturePack(mode: 'review' | 'use' | 'copy' | 'cancel' | 'on' | 'off' | 'none'): Promise<{ picked?: boolean; review?: PackReview; error?: string; state: State }>;
  // Text font: 'choose' asks for a font file and uses it for the chosen copy, 'default' goes back to the default font.
  mhf_textFont(mode: 'choose' | 'default'): Promise<{ picked?: boolean; error?: string; state: State }>;
  // Freedom DX: asks for the FDXDAT folder of the player's download and copies it into the copy's saves.
  mhf_fdxData(): Promise<{ picked?: boolean; error?: string; state: State }>;
};

const listeners = new Set<(e: LauncherEvent) => void>();
(window as unknown as { __mhfEvent: (e: LauncherEvent) => void }).__mhfEvent = (e) => listeners.forEach((l) => l(e));

export function onEvent(listener: (e: LauncherEvent) => void): () => void {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

const w = window as unknown as Partial<Native>;
export const isNative = typeof w.mhf_getState === 'function';

// ------------------------------------------------------------------ simulated backend (browser only)

function simulated(): Native {
  const emit = (e: LauncherEvent) => setTimeout(() => (window as unknown as { __mhfEvent: (e: LauncherEvent) => void }).__mhfEvent(e), 0);
  const mockArt = new Map<string, string>();
  const defaultKeys: Record<string, string> = {
    south: 'KeyK', east: 'KeyL', west: 'KeyJ', north: 'KeyI',
    left_shoulder: 'KeyQ', right_shoulder: 'KeyE', start: 'Enter', select: 'Backspace',
    up: 'ArrowUp', down: 'ArrowDown', left: 'ArrowLeft', right: 'ArrowRight',
    stick_up: 'KeyW', stick_down: 'KeyS', stick_left: 'KeyA', stick_right: 'KeyD',
  };
  const defaultPad: Record<string, string> = {
    south: 'south', east: 'east', west: 'west', north: 'north',
    left_shoulder: 'left_shoulder+left_trigger', right_shoulder: 'right_shoulder+right_trigger', start: 'start', select: 'back',
    up: 'dpad_up', down: 'dpad_down', left: 'dpad_left', right: 'dpad_right', stick: 'left',
  };
  const state: State = {
    version: '0.14.1-dev',
    platform: 'browser',
    pseudonym: 'Hunter',
    nostrKey: Array.from(crypto.getRandomValues(new Uint8Array(32)), (b) => b.toString(16).padStart(2, '0')).join(''),
    friends: [],
    blocked: [],
    settings: {
      scale: 4, fullscreen: false, textureFilter: 'auto', smoothTextures: false, smaa: false, packMipmaps: false, anisotropy: 16, widescreen: false, fps: 30, hudSize: 100, trueWeaponValues: false, fastSupplyBox: false,
      smithyBrowse: false, smithyLayout: false, analogCamera: false, analogCameraTurnSpeed: 100, analogCameraTiltSpeed: 100, mouseCamera: false, mouseCameraSpeed: 100,
      gatheringAssistance: false, skipIntro: false, hornSongs: false, hornSongsPlace: 'next-to-sheet', language: '', copyImage: false, useCustomArt: true, showGameIcon: true, musicVolume: 80, sfxVolume: 90,
      keys: { ...defaultKeys }, pad: { ...defaultPad }, adhocServer: '', adhocRoom: '', shareFriendLocation: true, checkUpdates: true,
      friendRelays: ['wss://nos.lol', 'wss://relay.primal.net', 'wss://nostr.mom', 'wss://offchain.pub', 'wss://relay.nostr.net'],
    },
    keyDefaults: defaultKeys,
    padDefaults: defaultPad,
    games: [],
    selectedDisc: '',
    stats: { secondsPlayed: 0, sessions: 0, lastPlayed: null },
    executable: { path: '', found: true },
    savesFolder: 'C:\\Users\\Hunter\\Documents\\MHForever\\saves',
    savesFolderCustom: false,
    texturePackInstalled: false,
  };
  const copy = () => JSON.parse(JSON.stringify(state)) as State;
  return {
    async mhf_getState() { return copy(); },
    async mhf_setSettings(s) { Object.assign(state.settings, s); return copy(); },
    async mhf_setGameArt(discId, kind, dataUrl) {
      const game = state.games.find((g) => g.discId === discId);
      if (game) {
        if (kind === 'cover') {
          game.hasCover = Boolean(dataUrl);
          game.coverVersion = (game.coverVersion ?? 0) + 1;
        } else {
          game.hasBanner = Boolean(dataUrl);
          game.bannerVersion = (game.bannerVersion ?? 0) + 1;
        }
      }
      if (dataUrl) mockArt.set(`${discId}:${kind}`, dataUrl);
      else mockArt.delete(`${discId}:${kind}`);
      return copy();
    },
    async mhf_getGameArt(discId, kind) {
      return mockArt.get(`${discId}:${kind}`) ?? '';
    },
    async mhf_setPseudonym(n) { state.pseudonym = n; return copy(); },
    async mhf_addGame() {
      let p = 0;
      const file = 'ULES01213.iso';
      emit({ type: 'verify', phase: 'reading', progress: 0, file });
      const tick = setInterval(() => {
        p += 0.07;
        if (p >= 1) {
          clearInterval(tick);
          // ?mock=3ds adds a 3DS cartridge instead, for working on what a 3DS copy shows.
          state.games = new URLSearchParams(location.search).get('mock') === '3ds'
            ? [{ id: 'mh4u', title: '4 Ultimate', region: 'Europe', discId: 'CTR-P-BFGP', version: '1.0', isoPath: 'C:\\Games\\mh4u.cci', verification: 'verified', supported: true, platform: '3ds' }]
            : [{ id: 'mhfu', title: 'Freedom Unite', region: 'Europe', discId: 'ULES01213', version: '1.01', isoPath: 'C:\\Games\\' + file, verification: 'verified', supported: true }];
          emit({ type: 'verified', game: state.games[0] });
          emit({ type: 'state', state: copy() });
        } else {
          emit({ type: 'verify', phase: 'hashing', progress: p, file });
        }
      }, 120);
      return { started: true };
    },
    async mhf_removeGame(id) { state.games = state.games.filter((g) => g.id !== id && g.discId !== id); return copy(); },
    async mhf_selectGame(discId) { state.selectedDisc = discId; return copy(); },
    async mhf_pickExecutable() { return copy(); },
    async mhf_play() {
      emit({ type: 'launch', phase: 'checking' });
      setTimeout(() => emit({ type: 'launch', phase: 'starting' }), 700);
      setTimeout(() => emit({ type: 'launch', phase: 'running' }), 1600);
      setTimeout(() => {
        state.stats.sessions += 1;
        state.stats.secondsPlayed += 3725;
        state.stats.lastPlayed = Math.floor(Date.now() / 1000);
        emit({ type: 'exited', code: 0, seconds: 3725 });
        emit({ type: 'state', state: copy() });
      }, 6000);
      return { started: true };
    },
    async mhf_copyText(text) { try { await navigator.clipboard.writeText(text); } catch { return false; } return true; },
    async mhf_exportIdentity() { return { saved: true }; },
    async mhf_setFriends(friends, blocked) { state.friends = friends; state.blocked = blocked; return copy(); },
    async mhf_setGameFriends() { return true; },
    async mhf_scanSaves() { return { picked: true, found: [{ folder: 'ULES01213', title: 'Game Data', exists: true }], note: '' }; },
    async mhf_importSaves() { return { imported: 1, backup: 'C:\\Users\\Hunter\\Documents\\MHForever\\saves\\ULES01213\\backups\\20261022-170000', error: '' }; },
    async mhf_probeServer(server) { await new Promise((r) => setTimeout(r, 300 + Math.random() * 700)); return server.includes('nowhere') ? null : 20 + Math.round(Math.random() * 250); },
    async mhf_updateInfo() { return { version: '0.7.0', page: 'https://github.com/Mango77x/MHForever/releases', size: 73_000_000 }; },
    async mhf_installUpdate() {
      let p = 0;
      const tick = setInterval(() => {
        p += 0.08;
        if (p < 1) emit({ type: 'updateProgress', phase: 'downloading', progress: p });
        else {
          clearInterval(tick);
          emit({ type: 'updateProgress', phase: 'verifying', progress: 1 });
          setTimeout(() => emit({ type: 'updateProgress', phase: 'installing', progress: 1 }), 500);
          setTimeout(() => emit({ type: 'updateReady', version: '0.7.0' }), 1200);
        }
      }, 120);
      return { started: true };
    },
    async mhf_savesFolder(mode) {
      state.savesFolderCustom = mode !== 'default';
      state.savesFolder = mode === 'default' ? 'C:\\Users\\Hunter\\Documents\\MHForever\\saves' : 'D:\\Games\\MHForever saves';
      return { picked: true, copied: mode === 'default' ? 0 : 1, error: '', state: copy() };
    },
    async mhf_fdxData() {
      state.fdxData = true;
      return { picked: true, state: copy() };
    },
    async mhf_textFont(mode) {
      if (mode === 'choose') {
        state.settings.textFont = 'C:\\Users\\Hunter\\AppData\\Roaming\\MHForever\\fonts\\ULES01213\\MyFont.ttf';
        state.settings.textFontName = 'MyFont.ttf';
      } else {
        delete state.settings.textFont;
        delete state.settings.textFontName;
      }
      return { picked: mode === 'choose', state: copy() };
    },
    async mhf_texturePack(mode) {
      const folder = 'D:\\Mods\\MH2G_KHD 1.3\\MAIN';
      const review: PackReview = {
        chosen: 'D:\\Mods\\MH2G_KHD 1.3', folder, game: 'ULES01213', label: 'Europe', ok: true, error: '', ini: 'textures_FU_EU.ini',
        keys: 6124, images: 6101, missing: 1, bytes: 2.62e9, installed: false,
        warnings: ['5 lines under [hashes] are not keys and were skipped'],
      };
      const use = (where: string, installed: boolean) => {
        state.settings.texturePack = where;
        state.settings.texturePackEnabled = true;
        state.settings.texturePackSummary = '6124 textures (textures_FU_EU.ini)';
        state.texturePackInstalled = installed;
      };
      if (mode === 'on' || mode === 'off') state.settings.texturePackEnabled = mode === 'on';
      else if (mode === 'none') { state.settings.texturePack = ''; state.settings.texturePackEnabled = false; state.texturePackInstalled = false; }
      else if (mode === 'review') return { picked: true, review, state: copy() };
      else if (mode === 'use') use(folder, false);
      else if (mode === 'copy') {
        let p = 0;
        const tick = setInterval(() => {
          p = Math.min(1, p + 0.07);
          emit({ type: 'texturePackProgress', progress: p, file: `${Math.round(p * 6101)}.ktx2` });
          if (p >= 1) {
            clearInterval(tick);
            use('C:\\Users\\Hunter\\AppData\\Roaming\\MHForever\\textures\\ULES01213', true);
            emit({ type: 'texturePackDone' });
            emit({ type: 'state', state: copy() });
          }
        }, 150);
      }
      return { error: '', state: copy() };
    },
  };
}

export const api: Native = isNative ? (w as Native) : simulated();

/** The copy the player chose in the Library, else the first one that can be played. */
export function selectedGame(state: State): Game | undefined {
  return state.games.find((g) => g.supported && g.discId === state.selectedDisc) ?? state.games.find((g) => g.supported);
}

/** The short region tag shown next to a game's name: (EU), (NA), (JP). */
export function regionTag(game: Game): string {
  switch (game.region) {
    case 'Europe': return 'EU';
    case 'North America': return 'NA';
    case 'Japan': return 'JP';
    default: return game.region;
  }
}
