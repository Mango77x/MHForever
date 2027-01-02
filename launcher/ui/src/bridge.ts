// Bridge between the UI and the native launcher (core/launcher/native/bridge.cpp).
//
// The native side binds `mhf_*` functions on `window` (each returns a Promise of JSON) and pushes events by calling
// `window.__mhfEvent(event)`. Opened in a plain browser (`npm run dev`), a simulated backend stands in so the UI can be
// designed without the native host.

import type { Wish, Wishlist } from './wishes';

// How the copy's own program compares with the one MHForever was made for: the same, another one, or a file that is cut
// short or damaged. 'unverified' is a copy that could not be looked at yet (its drive is not connected).
export type Verification = 'verified' | 'different' | 'incomplete' | 'unverified';
export type TextureFilter = 'auto' | 'linear' | 'nearest';

export interface Game {
  id: string;
  title: string;
  region: string; // or a patched edition's own name (FUComplete)
  market?: string; // EU, US or JP: the disc the copy comes from
  discId: string;
  savesId?: string; // the name of its saves folder, when the launcher says it (a translated copy uses the release's)
  iconUrl?: string | null; // the player's own ICON0.PNG as a bounded PNG data URL; absent when there is none
  hasCover?: boolean; // a cover file for the Library card exists in the launcher's data folder
  coverVersion?: number; // bumped when the cover changes, so the UI refetches it
  hasBanner?: boolean; // a banner file for Home exists in the launcher's data folder
  bannerVersion?: number; // bumped when the banner changes, so the UI refetches it
  version: string;
  // A 3DS game whose update this MHForever can run (absent otherwise): whether this copy has it ('added' by the player,
  // 'included' in the copy itself) and the version it makes the game.
  update?: 'none' | 'added' | 'included';
  updateVersion?: string;
  isoPath: string;
  verification: Verification;
  notice?: string; // what to tell the player when the check found something; empty or absent otherwise
  supported: boolean;
  platform?: string; // 'psp' or 'ps2' (a disc image), '3ds' (a cartridge image) or 'wiiu' (a .wua), each started with its console's runtime
  modsOn?: number; // how many mods are on: they pause its achievements
  achievements?: boolean; // its program signs in to RetroAchievements (which copies have a set is theirs to say)
  stats?: Stats; // this copy's own play time
}

// The player's RetroAchievements account (Settings), never with its token.
export interface RaAccount {
  signedIn: boolean;
  user: string;
  displayName: string;
  avatarUrl: string;
  points: number; // casual (softcore) points: what MHForever's unlocks add to
  pointsHardcore?: number; // hardcore points, earned elsewhere
  enabled: boolean; // achievements in games
}

// A copy's achievements with the player's unlocks (Home).
export interface RaAchievement {
  id: number;
  set?: number; // in RaGame.sets
  title: string;
  description: string;
  points: number;
  badgeUrl: string; // the locked picture while it is locked
  unlocked: boolean;
  rarity: number;
}
// One set of a copy's achievements: the game's own (core) or a subset loaded with it (Guild Master...).
export interface RaSet {
  title: string;
  iconUrl: string;
  core: boolean;
  unlocked: number;
  total: number;
  points: number;
  pointsTotal: number;
}
export interface RaGame {
  ok: boolean;
  sets?: RaSet[]; // the core set first
  error?: string;
  unknownCopy?: boolean;
  title?: string;
  iconUrl?: string;
  unlocked?: number;
  total?: number;
  points?: number;
  pointsTotal?: number;
  achievements?: RaAchievement[];
}

export interface Settings {
  scale: number; // 1..4
  fullscreen: boolean;
  textureFilter?: TextureFilter; // 'auto' (game default), 'linear' (bilinear 3D), or 'nearest' (pixelated 3D/2D)
  smoothTextures?: boolean; // legacy mirror of textureFilter === 'linear'
  fpsCounter?: boolean; // Freedom Unite: frames shown per second, in the top right corner
  smaa?: boolean; // SMAA 1x anti-aliasing on 3D scenes
  packMipmaps?: boolean; // texture packs: mip levels made for images that ship none (softer at a distance, no shimmer)
  anisotropy?: number; // texture packs: anisotropic filtering, 1 (off), 2, 4, 8 or 16
  widescreen?: boolean; // the 3D fills a window wider than the PSP's screen, 2D keeps its shape
  fps: number; // 30..180, a multiple of 30
  screenLayout?: string; // 3DS: where the two screens go ('top-corner', 'top', 'stacked', 'side', 'bottom-corner', 'hidden')
  cornerSize?: number; // 3DS: the small screen and the quest panels, in percent, 50..150 in steps of 10
  renderScale?: number; // 3DS: what is drawn, times the console's size, 1..8; 0 as large as the display needs
  integerScale?: boolean; // 3DS: the screens at whole multiples of the console's size
  screenFilter?: 'smooth' | 'sharp'; // 3DS: how the screens are fitted to the window
  controlsHintSeen?: boolean; // 4U: the kick and target camera notice was shown once
  removeMh3uDefenseBonus?: boolean; // 3 Ultimate: innate defense 50 -> 1; opt-in per copy
  frameCap?: number; // 4 Ultimate: at most this many pictures a second, 30 or 60
  nativeFrameRate?: boolean; // 3 Ultimate: the game's own 60 fps, and not 30 with interpolated frames
  hudSize?: number; // the quest HUD's size in percent, 50..100 in steps of 10
  trueWeaponValues: boolean; // menus show attack and element without the game's display multipliers
  fastTransitions?: boolean; // the black and loading screens outside quests run without waiting
  hideHelmet?: boolean; // Freedom Unite: the hunter is shown without the helmet they wear
  sendAllToBox?: boolean; // Freedom Unite: SELECT on the results screen sends everything to the Item Box
  questReturn?: boolean; // "Return from Quest" in the Start menu once a solo quest is done
  keyQuests?: boolean; // a label on the key quests at the quest counters
  hallChat?: boolean; // the players of an online hall write to each other (T key)
  loadouts?: boolean; // item sets and equipment set pages from an item box's menu (SELECT)
  weaponTree?: number; // the smithy's weapon tree: 0 off, 1 the weapons the hunter has discovered, 2 every weapon
  fastSupplyBox?: boolean; // the supply box takes the next button soon after a take-out
  hallSmithy?: boolean; // the hall's Felyne opens the smithy
  hallFelyneMeal?: boolean; // Triangle at a hall table opens the Felyne Kitchen's meals
  hallChangeEquipment?: boolean; // the hall's Small Item Box offers Change Equipment, and the others see the change
  damageNumbers?: boolean; // floating quest HUD for Freedom Unite and Portable 3rd
  damageOnlyMine?: boolean;
  damageStyle?: number;
  damageSize?: number;
  damageDuration?: number;
  damageSpread?: number;
  sharpnessGauge?: boolean; // how much of the sharpness colour is left, shown on the blade
  smithyBrowse?: boolean; // the smithy's lists scroll with the R (materials) or Info panel open
  smithyLayout?: boolean; // and with Info open, Info on the left, the list and its materials on the right
  analogCamera?: boolean; // the right stick moves the camera and the aim by how far it is pushed
  analogCameraTurnSpeed?: number; // and how fast, in percent of a full push: 50..200 in steps of 10
  analogCameraTiltSpeed?: number;
  analogAimSpeed?: number; // of the aim: 20..200 in steps of 10
  pspControls?: boolean; // Dos: attacks on Triangle and Circle, the camera on the right stick
  mouseCamera?: boolean; // the mouse moves them too, with or without the analog camera
  mouseCameraSpeed?: number; // its sensitivity in percent: 25..300 in steps of 25
  gatheringAssistance?: boolean; // nearby indicators and automatic gathering tools
  holdToGather?: boolean; // holding the button keeps gathering until the spot is used up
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
  useCustomArt?: boolean; // show the cover and banner the player uploaded or downloaded; off keeps the drawn scenery
  showGameIcon?: boolean; // show the small ICON0 badge on Library cards; off hides it
  steamGridDbApiKey?: string; // optional personal SteamGridDB API key, stored locally only
  autoFetchArtwork?: boolean; // automatically download missing covers/banners from SteamGridDB when a game is added
  musicVolume: number; // 0..100
  sfxVolume: number; // 0..100
  volume?: number; // 3DS and PS2: the whole sound, 0..100
  // Which physical key stands for which pad button: UI Events codes ("KeyK", "ArrowLeft"...), '' when unbound.
  keys: Record<string, string>;
  // Which controller button stands for which pad button: SDL gamepad names joined with '+', '' when unbound; `stick` is
  // 'left', 'right' or ''.
  pad: Record<string, string>;
  // The advanced controls: bindings by action (actions.ts). An action that is not here has none of its own.
  actions?: Record<string, string>;
  // The PSP ad hoc server used for online play, "host" or "host:port"; '' keeps the game offline.
  shareFriendLocation?: boolean;
  adhocServer: string;
  // The VPN server (docs/34-vpn-server.md): its address on the VPN, and the name of the certificate file kept.
  vpnHost: string;
  vpnCertificate: string;
  // The private room's code ("K7QF29XM"), '' for the public halls (docs/14-rooms-and-friends.md section 3).
  adhocRoom: string;
  checkUpdates: boolean; // ask GitHub for a newer release when the launcher starts
  graphicsCard?: 'auto' | 'high' | 'low'; // on a PC with more than one, which the games get
  discordPresence?: boolean; // the game being played shows on the player's Discord profile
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

// Something the hunter does that inputs can be bound to (core/host/game_actions.cpp).
export interface GameAction {
  id: string;
  tab: string;
  group: string; // a heading; for a weapon's action, the weapon
  label: string;
  when: number; // the situations it exists in, as bits
  weapon: number; // the weapon it is for, or -1
  simple: string[]; // the buttons that do it in the game, by the names of `keys` and `pad`
  command: string; // not a button of the game: something MHForever does ("chat", "wishlist")
  base: string; // the action of every weapon it stands in for, or ''
  preset: string; // its keys in the "Keyboard and mouse" layout
}

export interface State {
  version: string;
  platform: string;
  graphicsCards?: string[]; // the PC's, the faster first (Windows)
  pseudonym: string;
  nostrKey: string; // the secret key of the player's friends identity (hex), derived from the identity seed
  friends: FriendEntry[];
  blocked: string[]; // keys whose friend requests are ignored
  settings: Settings;
  keyDefaults: Record<string, string>; // what "Restore defaults" puts back (Settings → Controls)
  padDefaults: Record<string, string>;
  actions?: GameAction[]; // of the selected game; empty for one without a list
  games: Game[];
  selectedDisc: string; // the copy Home, Settings and Play work on (chosen in the Library)
  stats: Stats; // every game together; each copy's own is in its Game
  executable: { path: string; found: boolean };
  savesFolder: string; // where the saves are kept (Settings > Storage)
  savesFolderCustom: boolean; // the player chose it; false: the default one
  texturePackInstalled: boolean; // the shown copy's texture pack is MHForever's copy of it (removing it deletes it)
  texturePackMissing?: boolean; // its folder is gone
  mods?: { supported?: boolean; on?: number; items?: ModItem[] }; // the shown copy's mods, the one that wins first
  fdxData?: boolean; // the shown copy's saves hold Freedom DX's FDXDAT folder
  retroAchievements?: RaAccount;
}

// A mod of the shown copy (Game settings > Mods).
export interface ModItem {
  id: string;
  name: string;
  author: string;
  description: string;
  kind: string; // "Great Sword", "Armor set", "Files"
  problem: string; // why it cannot be used, or ''
  note: string;
  on: boolean;
  picture: boolean;
  chooses: boolean; // equipment: the player says what it replaces
  choice: string; // the key of that, or ''
  replaces: string; // and its name
  conflicts: string[]; // the mods above it that replace the same files
  options: ModOption[]; // what the player can change in its code
}

export interface ModOption {
  name: string;
  label: string;
  detail: string;
  type: 'switch' | 'number' | 'choice';
  value: string; // '1', '0.25', or the place in choices
  changed: boolean; // from the author's
  shownWith: string; // the switch that must be on for it to show, or ''
  min?: string;
  max?: string;
  step?: string;
  decimals?: number;
  unit?: string;
  choices: string[];
}

export interface ModDetails {
  picture: string; // a data: address, or ''
  choices: { name: string; key: string }[];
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
  | { type: 'verify'; phase: 'reading' | 'checking' | 'preparing' | 'copying'; progress: number; file: string }
  | { type: 'verified'; game: Game }
  | { type: 'verifyFailed'; message: string }
  | { type: 'launch'; phase: 'checking' | 'starting' | 'running' }
  | { type: 'exited'; code: number; seconds: number; slowCard?: string; fastCard?: string } // slowCard: it drew with that one although the PC has fastCard
  | { type: 'launchFailed'; message: string }
  | { type: 'state'; state: State }
  | { type: 'gameFriend'; action: 'invite' | 'dismiss'; key: string } // the player's choice in the game's Online tab
  | ({ type: 'update' } & UpdateInfo)
  | { type: 'updateProgress'; phase: 'downloading' | 'verifying' | 'installing'; progress: number }
  | { type: 'updateReady'; version: string }
  | { type: 'updateFailed'; message: string }
  | { type: 'texturePackProgress'; progress: number; file: string }
  | { type: 'texturePackDone' }
  | { type: 'texturePackFailed'; message: string }
  | { type: 'wiki'; game: string; status: 'ready' | 'failed' | 'unavailable'; message?: string }
  | { type: 'artFetchProgress'; discId: string; title: string; done: number; total: number }
  | { type: 'artFetchDone'; covers: number; banners: number; skipped: number; autoFetch: boolean; error?: string; errorCode?: string };

// The game wiki (docs/17-wiki.md): read from the player's copy by the game program, laid out as
// each game's reader writes it (games/<id>/wiki). Texts are per language ({en: ..., fr: ...}). A section
// or a number a game's reader does not know is left out: the page then does not show it.
export type WikiText = Record<string, string>;
export type WikiElement = { type: string; value: number; name: WikiText; awaken?: boolean }; // awaken: only with that skill
export type WikiMaterial = { item: number; quantity: number };
export type WikiSkillPoints = { tree: number; points: number };
export type Element = 'fire' | 'water' | 'thunder' | 'ice' | 'dragon';
export interface WikiQuest {
  id: number; file?: number; group?: string; level: number; fee?: number; reward?: number; minutes?: number; map?: number; mapName?: WikiText;
  keyQuest?: boolean; // not every game tells it; absent means unknown, not inferred from quest text or id.
  target?: { kind: 'monster' | 'item'; id: number; count: number };
  text: Record<string, { name: string; goal: string; failure?: string; description?: string; monsters?: string; client?: string; subGoal?: string }>;
}
export interface WikiData {
  schema: number;
  game: string;
  disc: string;
  languages: string[];
  // icon, iconColor: the game's; iconSprite: the item's square in itemIcons.sheet (none when the icons could not be read).
  // type: 1 an item used in the field, 2 ammunition, 4 a coating, 0 the others.
  items?: { id: number; name: WikiText; description?: WikiText; rarity?: number; maxCarry?: number; type?: number; icon?: number; iconColor?: number; buy?: number; sell?: number; iconSprite?: number }[];
  // The item icons as the game draws them: `count` squares of `size` pixels, `columns` a row, in one PNG (a data: URL).
  itemIcons?: { size: number; columns: number; count: number; sheet: string };
  // id is unique per kind. upgradeFrom, upgradeInto: weapon ids of the same kind, possibly of another class. iconSprite: the
  // weapon's square in weaponIcons.sheet (its class's icon in its rarity's colour). rawAttack and
  // sharpness (each colour's hits, from red to purple, without and with Sharpness +1) are not shown yet. 4 Ultimate also
  // has a gunlance's shelling and a switch axe's or a charge blade's phial.
  weapons?: {
    uid: string; id: number; kind: 'blade' | 'gun' | string; class: number; className?: WikiText; name: WikiText; description?: WikiText; rarity: number;
    attack?: number; rawAttack?: number; affinity?: number; defense?: number; slots?: number; price?: number; element?: WikiElement | null; status?: WikiElement | null;
    upgradeFrom?: number[]; upgradeInto?: number[]; upgradeMaterials?: WikiMaterial[]; create?: WikiMaterial[][]; iconSprite?: number;
    sharpness?: { max: number; bar: number[]; barPlus1?: number[] }; shelling?: { type: WikiText; level: number }; phial?: WikiText;
  }[];
  // The game's colour of each rarity ('#rrggbb', by rarity - 1), and the weapon icons in them: a row per class, a column
  // per rarity.
  rarityColors?: string[];
  weaponIcons?: { size: number; columns: number; count: number; sheet: string };
  // A piece's skills: points per skill tree. create: its recipes (lists of materials). set: its armor set, in a game that
  // numbers them (the page puts the others' together itself).
  armor?: {
    uid: string; id: number; slot: string; set?: number; name: WikiText; description?: WikiText; male: boolean; female: boolean;
    blademaster: boolean; gunner: boolean; rarity: number; defense?: number; slots?: number; price?: number;
    resistances?: Record<string, number>; skills: WikiSkillPoints[]; create?: WikiMaterial[][];
  }[];
  // Schema 10: the skills a tree's total gives, from the most points to the fewest (+20 to -20).
  skillTrees?: { id: number; name: WikiText; description?: WikiText; skills?: { points: number; skill: number }[] }[];
  skills?: { id: number; name: WikiText; description?: WikiText }[];
  decorations?: { item: number; slots?: number; skills: WikiSkillPoints[]; materials?: WikiMaterial[]; create?: WikiMaterial[][] }[]; // create: every recipe, when there are several
  combinations?: { number: number; a: number; b: number; result?: number; rate?: number; min?: number; max?: number }[]; // min, max: how many it makes, when not 1
  tripleCombinations?: { number: number; a: number; b: number; c: number; result?: number; rate?: number; min?: number; max?: number }[]; // Dos: three items
  // Schema 4. Each shop's stock per stage of the player's progress (Granny's: one of five a day), item ids.
  shops?: { id: 'village' | 'guild' | 'granny' | 'pokke_points' | string; stock: number[][]; special?: number[] }[]; // special: sold apart from the stages
  // The Pokke Farm: the Mining Point and the Insect Thicket per stage of progress, the fishing pier, the fields (any
  // harvest, then per planted seed) and Trenya's boat (per destination, per kind of trip).
  farm?: {
    mining?: number[][];
    bugs?: number[][];
    fishing?: number[];
    fields?: { any?: number[]; seeds: { seed: number; items: number[] }[] };
    trenya?: number[][][];
  };
  // Monster drops: per monster, lists per quest column (null: none). Carves are [item, percent], with the quantity in some games; capture and part
  // break rewards [item, percent, quantity]. A column is 0 the first Guild quests, 1 low rank, 2 high rank,
  // 3 treasure, 4 training, 5 G rank (carves have a 7th, for some quests) in Freedom Unite; another game names its own in
  // dropColumns ('low', 'high', 'g'...).
  dropColumns?: string[];
  monsterDrops?: {
    monster: number;
    carve?: (number[][] | null)[];
    tail?: (number[][] | null)[];
    shiny?: (number[][] | null)[];
    frenzy?: (number[][] | null)[]; // when frenzied or apex, [item, percent, quantity]
    rewards?: { capture?: boolean; part?: number; name?: WikiText; lists: (number[][] | null)[] }[];
  }[];
  // A capture's and a part break's reward slots: each its chance out of 32, the draws stop at the first miss.
  captureDraws?: number[];
  breakDraws?: number[];
  // Each quest's rewards ([item, percent, quantity]) and column. repel: when its monster is repelled; subquest: the sub-quest's.
  questRewards?: { id: number; column?: number; lists: { additional: boolean; repel?: boolean; subquest?: boolean; condition?: 'part' | 'damage' | string; items: number[][] }[] }[];
  // Gathering in quests: per map and rank, what its gathering points can give.
  gathering?: { map: number; mapName?: WikiText; rank: 'low' | 'high' | 'g' | 'arena' | string; items: number[] }[];
  // A monster's class and the game's notes on it (the gallery's), when it has some. weakness: the element that does it the most
  // damage, or the two that do about the same; left out when it has none to speak of.
  // The monster icons (`size`-pixel cells, `columns` a row, 8 rows without a `count`; `unknown` is the question mark) and each monster's cell.
  monsterIcons?: { size: number; columns: number; count?: number; unknown?: number; sheet: string };
  monsters?: { id: number; name: WikiText; kind?: WikiText; notes?: WikiText[]; icon?: number; weakness?: Element[] }[];
  // A quest's text per language: its name, goal, failure conditions, description, main monsters (two lines) and client.
  // group: where it is taken, in a game whose quest numbers do not tell (wikiGames.ts).
  quests?: WikiQuest[];
  // Each quest's large monsters. intruders: those that may come besides, [monster, percent].
  questMonsters?: { id: number; monsters: number[]; intruders?: number[][] }[];
}
export type WikiReply =
  | { status: 'ready'; wiki: WikiData }
  | { status: 'building' }
  | { status: 'unavailable' | 'failed'; message: string };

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
  mhf_fetchGameArt(discId: string, overwrite: boolean): Promise<{ started: boolean; error?: string }>;
  mhf_setPseudonym(name: string): Promise<State>;
  mhf_addGame(): Promise<{ started: boolean }>;
  mhf_removeGame(id: string): Promise<State>;
  mhf_pickExecutable(): Promise<State>;
  mhf_vpnCertificate(mode: 'add' | 'remove'): Promise<{ error?: string; state: State }>;
  mhf_selectGame(discId: string): Promise<State>;
  mhf_play(id: string): Promise<{ started: boolean }>;
  mhf_copyText(text: string): Promise<boolean>;
  mhf_exportIdentity(): Promise<{ saved: boolean }>;
  mhf_setFriends(friends: FriendEntry[], blocked: string[]): Promise<State>;
  // Who is where, and the invites, for the game's Online tab while it runs.
  mhf_setGameFriends(entries: GameFriend[]): Promise<boolean>;
  mhf_scanSaves(gameId: string): Promise<SaveScan>; // asks for a folder, looks for the saves of that game in it
  mhf_importSaves(): Promise<SaveImportResult>; // imports what the last scan found
  mhf_shareLog(): Promise<{ error?: string }>; // Android: offers the last game's log to the player's other apps
  mhf_exportSaves(gameId: string): Promise<{ picked: boolean; error?: string }>; // Android: copies the saves into a folder the player chooses
  mhf_probeServer(server: string): Promise<number | null>; // milliseconds to connect to an ad hoc server, null when it cannot
  // Chooses a folder for the saves (copying them there), or goes back to the default one with 'default'.
  mhf_updateInfo(): Promise<UpdateInfo | null>; // the newer release the start-up check found, if any
  mhf_installUpdate(): Promise<{ started: boolean }>; // download, check, install and restart (events: updateProgress...)
  mhf_savesFolder(mode: '' | 'default'): Promise<{ picked: boolean; copied?: number; error?: string; state: State }>;
  // Texture packs: 'review' asks for a folder and reviews the pack in it, 'use' uses it where it is, 'copy' copies it
  // into MHForever's folder (events: texturePackProgress, then texturePackDone or texturePackFailed), 'cancel' stops the
  // copy, 'on'/'off' switch it, 'none' forgets it (deleting MHForever's copy).
  mhf_texturePack(mode: 'review' | 'use' | 'copy' | 'cancel' | 'on' | 'off' | 'none'): Promise<{ picked?: boolean; copying?: boolean; review?: PackReview; error?: string; state: State }>;
  // Mods of the chosen copy: 'file' and 'folder' ask for one and add the mods in it, 'on', 'off', 'up', 'down' and 'remove'
  // change the mod `id`, 'choose' says what it replaces (a key of its choices) and turns it on, 'details' only reads.
  // 'option' sets its option `value` to `to`, and 'defaults' puts all of them back.
  mhf_mods(action: 'file' | 'folder' | 'on' | 'off' | 'up' | 'down' | 'remove' | 'choose' | 'details' | 'option' | 'defaults', id?: string, value?: string, to?: string): Promise<{ added?: number; error?: string; details?: ModDetails; state?: State }>;
  // Text font: 'choose' asks for a font file and uses it for the chosen copy, 'default' goes back to the default font.
  mhf_textFont(mode: 'choose' | 'default'): Promise<{ picked?: boolean; error?: string; state: State }>;
  // Freedom DX: asks for the FDXDAT folder of the player's download and copies it into the copy's saves.
  mhf_fdxData(): Promise<{ picked?: boolean; error?: string; state: State }>;
  // The chosen 3DS copy's update: 'add' asks for its .cia and keeps a copy of it, 'remove' goes back to the game without it.
  mhf_gameUpdate(mode: 'add' | 'remove'): Promise<{ picked?: boolean; error?: string; state: State }>;
  // The wiki of the chosen copy of a game: 'building' starts reading it from the copy (a 'wiki' event says when it is done).
  mhf_getWiki(gameId: string): Promise<WikiReply>;
  mhf_rebuildWiki(gameId: string): Promise<WikiReply>; // reads it again from the copy
  // A wishlist of the chosen copy of a game, and what the hunter has as the game last wrote it. hunter: a key, '' for the shared
  // list, null for the hunter last played. Setting a hunter's makes it; null entries delete it.
  mhf_getWishlist(gameId: string, hunter: string | null): Promise<Wishlist>;
  mhf_setWishlist(gameId: string, hunter: string, entries: Wish[] | null): Promise<Wishlist>;
  // RetroAchievements: each sends a state event when done. The password is sent once and never kept.
  mhf_raSignIn(user: string, password: string): Promise<{ ok: boolean; error?: string; refused?: boolean }>;
  mhf_raSignOut(): Promise<State>;
  mhf_raSetEnabled(on: boolean): Promise<State>;
  mhf_raGame(discId: string): Promise<RaGame>;
  mhf_raOpenAchievement(id: number): Promise<{ opened: boolean }>; // its page on retroachievements.org, in the browser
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
  const wishes: Record<string, Wish[]> = { '': [] };
  const wishlist = (hunter: string): Wishlist => ({
    synced: true, hunter: wishes[hunter] ? hunter : '', entries: wishes[hunter] ?? wishes[''], owned: null, ownedBy: '',
    hunters: [{ key: '416e61', name: 'Ana', own: !!wishes['416e61'] }, { key: '426f', name: 'Bo', own: !!wishes['426f'] }],
  });
  // A few of Freedom Unite's actions (core/host/game_actions.cpp).
  const actions = ([
    ['move.forward', 'hunt', 'Moving', 'Forward', 7, -1, 'stick_up', '', '', 'KeyW'],
    ['hunt.run', 'hunt', 'Weapon away', 'Run', 1, -1, 'right_shoulder', '', '', 'ShiftLeft'],
    ['hunt.crouch', 'hunt', 'Weapon away', 'Crouch, or roll while moving', 1, -1, 'south', '', '', 'Space|ControlLeft'],
    ['hunt.gather', 'hunt', 'Weapon away', 'Gather, carve and use', 1, -1, 'east', '', '', 'KeyE'],
    ['items.use', 'items', 'Items', 'Use the item', 1, -1, 'west', '', '', 'KeyF'],
    ['items.next', 'items', 'Items', 'Next item', 1, -1, 'left_shoulder+east', '', '', 'WheelDown'],
    ['camera.center', 'camera', 'Buttons', 'Center behind the hunter', 7, -1, 'left_shoulder', '', '', 'Mouse3'],
    ['camera.left', 'camera', 'Buttons', 'Turn left', 7, -1, 'left', '', '', 'ArrowLeft'],
    ['village.talk', 'village', 'Village and hall', 'Talk', 4, -1, 'south', '', '', 'KeyE|Mouse1'],
    ['online.chat', 'village', 'Online', 'Hall chat', 15, -1, '', 'chat', '', 'KeyT'],
    ['wiki.wishlist', 'items', 'Wiki', 'Show the wishlist', 15, -1, '', 'wishlist', '', 'KeyY'],
    ['menu.confirm', 'menu', 'Menus', 'Confirm', 8, -1, 'south', '', '', 'Space|Mouse1'],
    ['menu.back', 'menu', 'Menus', 'Back', 8, -1, 'east', '', '', 'Backspace|Mouse2'],
    ['hunt.draw', 'weapon', 'All weapons', 'Draw the weapon', 1, -1, 'north', '', '', 'Mouse1'],
    ['weapon.first', 'weapon', 'All weapons', 'Main attack', 2, -1, 'north', '', '', 'Mouse1'],
    ['weapon.second', 'weapon', 'All weapons', 'Second attack', 2, -1, 'east', '', '', 'Mouse2'],
    ['weapon.third', 'weapon', 'All weapons', 'Special attack', 2, -1, 'north+east', '', '', 'Mouse4'],
    ['weapon.sheathe', 'weapon', 'All weapons', 'Put the weapon away', 2, -1, 'west', '', '', 'KeyR'],
    ['great_sword.draw', 'weapon', 'Great Sword', 'Draw the weapon', 1, 0, 'north', '', 'hunt.draw', ''],
    ['great_sword.overhead', 'weapon', 'Great Sword', 'Overhead slash, hold to charge', 2, 0, 'north', '', 'weapon.first', ''],
    ['great_sword.side', 'weapon', 'Great Sword', 'Side slash', 2, 0, 'east', '', 'weapon.second', ''],
    ['great_sword.guard', 'weapon', 'Great Sword', 'Guard', 2, 0, 'right_shoulder', '', '', 'ControlLeft'],
    ['gunlance.draw', 'weapon', 'Gunlance', 'Draw the weapon', 1, 9, 'north', '', 'hunt.draw', ''],
    ['gunlance.thrust', 'weapon', 'Gunlance', 'Thrust', 2, 9, 'north', '', 'weapon.first', ''],
    ['gunlance.shell', 'weapon', 'Gunlance', 'Shell', 2, 9, 'east', '', 'weapon.second', ''],
    ['gunlance.guard', 'weapon', 'Gunlance', 'Guard', 2, 9, 'right_shoulder', '', '', 'ControlLeft'],
    ['gunlance.reload', 'weapon', 'Gunlance', 'Reload', 2, 9, 'right_shoulder+east', '', '', 'KeyG'],
    ['gunlance.wyvern_fire', 'weapon', 'Gunlance', 'Wyvern\'s Fire', 2, 9, 'right_shoulder+north+east', '', '', 'KeyX'],
  ] as const).map(([id, tab, group, label, when, weapon, simple, command, base, preset]): GameAction => (
    { id, tab, group, label, when, weapon, simple: simple ? simple.split('+') : [], command, base, preset }));
  const state: State = {
    version: '0.28.0-dev',
    platform: new URLSearchParams(location.search).get('platform') ?? 'browser', // ?platform=android shows the page as the phone has it
    graphicsCards: new URLSearchParams(location.search).has('cards') ? ['NVIDIA GeForce RTX 4070', 'AMD Radeon(TM) Graphics'] : undefined, // ?cards: a PC with two
    pseudonym: 'Hunter',
    nostrKey: Array.from(crypto.getRandomValues(new Uint8Array(32)), (b) => b.toString(16).padStart(2, '0')).join(''),
    friends: [],
    blocked: [],
    settings: {
      scale: 4, removeMh3uDefenseBonus: false, fullscreen: false, textureFilter: 'auto', smoothTextures: false, smaa: false, fpsCounter: false, packMipmaps: false, anisotropy: 16, widescreen: false, fps: 30, hudSize: 100, trueWeaponValues: false, fastSupplyBox: false, fastTransitions: false, hideHelmet: false, questReturn: false, sendAllToBox: false, keyQuests: false, loadouts: false, weaponTree: 0, hallChat: false, hallChangeEquipment: false, hallSmithy: false, hallFelyneMeal: false, sharpnessGauge: false,
      smithyBrowse: false, smithyLayout: false, analogCamera: false, analogCameraTurnSpeed: 100, analogCameraTiltSpeed: 100, analogAimSpeed: 100, mouseCamera: false, mouseCameraSpeed: 100,
      gatheringAssistance: false, holdToGather: false, skipIntro: false, hornSongs: false, hornSongsPlace: 'next-to-sheet', language: '', copyImage: false, useCustomArt: true, showGameIcon: true, steamGridDbApiKey: '', autoFetchArtwork: true, musicVolume: 80, sfxVolume: 90,
      keys: { ...defaultKeys }, pad: { ...defaultPad }, adhocServer: '', vpnHost: '', vpnCertificate: '', adhocRoom: '', shareFriendLocation: true, checkUpdates: true, discordPresence: true,
      friendRelays: ['wss://nos.lol', 'wss://relay.primal.net', 'wss://nostr.mom', 'wss://offchain.pub', 'wss://relay.nostr.net'],
    },
    keyDefaults: defaultKeys,
    padDefaults: defaultPad,
    actions,
    games: [],
    selectedDisc: '',
    stats: { secondsPlayed: 0, sessions: 0, lastPlayed: null },
    executable: { path: '', found: true },
    savesFolder: 'C:\\Users\\Hunter\\Documents\\MHForever\\saves',
    savesFolderCustom: false,
    texturePackInstalled: false,
    mods: { supported: true, on: 0, items: [] },
    retroAchievements: { signedIn: false, user: '', displayName: '', avatarUrl: '', points: 0, enabled: true },
  };
  const copy = () => JSON.parse(JSON.stringify(state)) as State;
  const raBadge = (hue: number, on: boolean) => `data:image/svg+xml,${encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" rx="8" fill="hsl(${hue},${on ? 60 : 0}%,${on ? 45 : 25}%)"/><circle cx="32" cy="32" r="16" fill="hsl(${hue},${on ? 70 : 0}%,${on ? 70 : 40}%)"/></svg>`)}`;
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
    async mhf_fetchGameArt(discId, overwrite) {
      if (!state.settings.steamGridDbApiKey) {
        return { started: false, error: 'Add a SteamGridDB API key in Settings first.' };
      }
      const targets = state.games.filter((g) => !discId || g.discId === discId);
      setTimeout(() => {
        let covers = 0;
        let banners = 0;
        let skipped = 0;
        targets.forEach((g, idx) => {
          emit({ type: 'artFetchProgress', discId: g.discId, title: g.title, done: idx + 1, total: targets.length });
          if (!overwrite && g.hasCover && g.hasBanner) {
            skipped += 1;
            return;
          }
          if (overwrite || !g.hasCover) { g.hasCover = true; g.coverVersion = (g.coverVersion ?? 0) + 1; covers += 1; }
          if (overwrite || !g.hasBanner) { g.hasBanner = true; g.bannerVersion = (g.bannerVersion ?? 0) + 1; banners += 1; }
        });
        emit({ type: 'state', state: copy() });
        emit({ type: 'artFetchDone', covers, banners, skipped, autoFetch: false });
      }, 300);
      return { started: true };
    },
    async mhf_setPseudonym(n) { state.pseudonym = n; return copy(); },
    async mhf_raSignIn(user, password) {
      await new Promise((r) => setTimeout(r, 600));
      if (password !== 'hunter') return { ok: false, refused: true, error: 'RetroAchievements did not accept this user name and password.' };
      state.retroAchievements = { signedIn: true, user, displayName: user, avatarUrl: raBadge(30, true), points: 1240, enabled: true };
      emit({ type: 'state', state: copy() });
      return { ok: true };
    },
    async mhf_raSignOut() { state.retroAchievements = { signedIn: false, user: '', displayName: '', avatarUrl: '', points: 0, enabled: true }; emit({ type: 'state', state: copy() }); return copy(); },
    async mhf_raSetEnabled(on) { if (state.retroAchievements) state.retroAchievements.enabled = on; emit({ type: 'state', state: copy() }); return copy(); },
    async mhf_raOpenAchievement(id) { window.open(`https://retroachievements.org/achievement/${id}`, '_blank'); return { opened: true }; },
    async mhf_raGame() {
      await new Promise((r) => setTimeout(r, 500));
      const achievements = Array.from({ length: 30 }, (_, i) => ({
        id: 1000 + i, title: `Achievement ${i + 1}`, description: 'Something to do in the game.', points: [5, 10, 25][i % 3],
        badgeUrl: raBadge((i * 37) % 360, i % 4 === 0), unlocked: i % 4 === 0, rarity: 50 - i,
      }));
      const subset = Array.from({ length: 8 }, (_, i) => ({
        id: 2000 + i, set: 1, title: `Subset achievement ${i + 1}`, description: 'Something harder.', points: 10,
        badgeUrl: raBadge((i * 53) % 360, i < 2), unlocked: i < 2, rarity: 10,
      }));
      const count = (list: typeof achievements, core: boolean, title: string) => {
        const won = list.filter((a) => a.unlocked);
        return { title, iconUrl: '', core, unlocked: won.length, total: list.length,
          points: won.reduce((n, a) => n + a.points, 0), pointsTotal: list.reduce((n, a) => n + a.points, 0) };
      };
      const sets = [count(achievements, true, 'Monster Hunter Freedom Unite'), count(subset, false, 'Guild Master')];
      const { unlocked, total, points, pointsTotal } = sets[0];
      return { ok: true, title: 'Monster Hunter Freedom Unite', unlocked, total, points, pointsTotal, sets, achievements: [...achievements.map((a) => ({ ...a, set: 0 })), ...subset] };
    },
    async mhf_addGame() {
      let p = 0;
      const file = 'ULES01213.iso';
      emit({ type: 'verify', phase: 'reading', progress: 0, file });
      const tick = setInterval(() => {
        p += 0.07;
        if (p >= 1) {
          clearInterval(tick);
          // ?mock=3ds adds a 3DS cartridge instead, ?mock=ps2 a PS2 disc and ?mock=wiiu a Wii U one, for working on what such a copy shows.
          const mock = new URLSearchParams(location.search).get('mock');
          state.games = mock === 'ps2'
            ? [{ id: 'mhdos', title: 'Dos', region: 'English patch', discId: 'SLPM-66280-EN', savesId: 'SLPM-66280', version: '1.04', isoPath: 'C:\\Games\\dos.iso', verification: 'verified', supported: true, platform: 'ps2', market: 'JP', achievements: true }]
            : mock === '3ds'
            ? [{ id: 'mh4u', title: '4 Ultimate', region: 'Europe', discId: 'CTR-P-BFGP', version: '1.0', isoPath: 'C:\\Games\\mh4u.cci', verification: 'verified', supported: true, platform: '3ds', update: 'none', updateVersion: '1.1' }]
            : mock === 'wiiu'
            ? [{ id: 'mh3u_wiiu', title: '3 Ultimate (Wii U)', region: 'Europe', discId: 'WUP-P-AHDP', version: '1.0', isoPath: 'C:\\Games\\mh3u.wua', verification: 'verified', supported: true, platform: 'wiiu' }]
            : [{ id: 'mhfu', title: 'Freedom Unite', region: 'Europe', discId: 'ULES01213', version: '1.01', isoPath: 'C:\\Games\\' + file, verification: 'verified', supported: true }];
          if (mock === 'wiiu') state.mods = undefined; // it has none
          emit({ type: 'verified', game: state.games[0] });
          emit({ type: 'state', state: copy() });
        } else {
          emit({ type: 'verify', phase: 'checking', progress: p, file });
        }
      }, 120);
      return { started: true };
    },
    async mhf_removeGame(id) { state.games = state.games.filter((g) => g.id !== id && g.discId !== id); return copy(); },
    async mhf_selectGame(discId) { state.selectedDisc = discId; return copy(); },
    async mhf_pickExecutable() { return copy(); },
    async mhf_vpnCertificate(mode) { state.settings.vpnCertificate = mode === 'add' ? 'hunter.ovpn' : ''; return { state: copy() }; },
    async mhf_play() {
      emit({ type: 'launch', phase: 'checking' });
      setTimeout(() => emit({ type: 'launch', phase: 'starting' }), 700);
      setTimeout(() => emit({ type: 'launch', phase: 'running' }), 1600);
      setTimeout(() => {
        const played = selectedGame(state);
        for (const stats of [state.stats, ...(played ? [played.stats ??= { secondsPlayed: 0, sessions: 0, lastPlayed: null }] : [])]) {
          stats.sessions += 1;
          stats.secondsPlayed += 3725;
          stats.lastPlayed = Math.floor(Date.now() / 1000);
        }
        emit({ type: 'exited', code: 0, seconds: 3725, ...(state.graphicsCards && state.settings.graphicsCard !== 'low' ? { slowCard: state.graphicsCards[1], fastCard: state.graphicsCards[0] } : {}) });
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
    async mhf_shareLog() { return { error: '' }; },
    async mhf_exportSaves() { return { picked: true, error: '' }; },
    async mhf_getWiki() { return { status: 'unavailable', message: 'The wiki is read from your copy by the desktop launcher.' }; },
    async mhf_rebuildWiki() { return { status: 'unavailable', message: 'The wiki is read from your copy by the desktop launcher.' }; },
    async mhf_getWishlist(_game, hunter) { return wishlist(hunter ?? ''); },
    async mhf_setWishlist(_game, hunter, entries) { if (entries) wishes[hunter] = entries; else delete wishes[hunter]; return wishlist(hunter); },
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
    async mhf_gameUpdate(mode) {
      if (mode === 'add') await new Promise((done) => setTimeout(done, 2000)); // checked and prepared
      for (const g of state.games) {
        if (g.update) Object.assign(g, mode === 'add' ? { update: 'added', version: '1.1' } : { update: 'none', version: '1.0' });
      }
      return { picked: mode === 'add', state: copy() };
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
    async mhf_mods(action, id, value, to) {
      const choices = ['Defender', 'Iron Sword', 'Buster Sword', 'Jawblade', 'Giant Jawblade', 'Bone Blade', 'Red Wing', 'Rathalos Firesword'].map((name, i) => ({ name, key: String(1465 + i) }));
      const mods = state.mods ??= { supported: true, on: 0, items: [] };
      const items = mods.items ??= [];
      if (action === 'details') return { details: { picture: raBadge(items.findIndex((m) => m.id === id) * 90 + 20, true), choices: choices } };
      const mod = items.find((m) => m.id === id);
      const at = items.findIndex((m) => m.id === id);
      const blank = { description: '', problem: '', note: '', on: false, picture: true, chooses: false, choice: '', replaces: '', conflicts: [], options: [] as ModOption[] };
      if (action === 'file') items.unshift({ ...blank, id: `sword${items.length}`, name: 'Crystal great sword', author: 'Someone', kind: 'Great Sword', chooses: true });
      if (action === 'folder') items.unshift({ ...blank, id: `files${items.length}`, name: 'Turn with the camera', author: 'Someone', kind: 'Code', on: true, options: [
        { name: 'enabled', label: 'Turn with the camera', detail: '', type: 'switch', value: '1', changed: false, shownWith: '', choices: [] },
        { name: 'speed', label: 'Turn speed', detail: 'How fast the hunter turns.', type: 'number', value: '0.25', changed: false, shownWith: 'enabled', min: '0.05', max: '0.8', step: '0.05', decimals: 2, unit: '', choices: [] },
        { name: 'side', label: 'Side of the screen', detail: '', type: 'choice', value: '0', changed: false, shownWith: '', choices: ['Left', 'Right'] },
      ] });
      const option = mod?.options.find((o) => o.name === value);
      if (option && action === 'option') { option.value = to ?? option.value; option.changed = true; }
      if (action === 'defaults') mod?.options.forEach((o) => { o.value = { enabled: '1', speed: '0.25', side: '0' }[o.name] ?? o.value; o.changed = false; });
      if (mod && (action === 'on' || action === 'off')) mod.on = action === 'on';
      if (mod && action === 'choose') { mod.on = true; mod.choice = value ?? ''; mod.replaces = choices.find((c) => c.key === value)?.name ?? ''; }
      if (mod && action === 'remove') items.splice(at, 1);
      if (mod && (action === 'up' || action === 'down')) { items.splice(at, 1); items.splice(Math.max(0, at + (action === 'up' ? -1 : 1)), 0, mod); }
      mods.on = items.filter((m) => m.on).length;
      return { added: action === 'file' || action === 'folder' ? 1 : undefined, state: copy() };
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
