import { ProjectHub } from './ProjectHub';
import type React from 'react';
import { useCallback, useEffect, useRef, useState } from 'react';
import { AnimatePresence, MotionConfig, motion } from 'motion/react';
import { newerApk } from './androidUpdate';
import { api, onEvent, selectedGame, type Game, type LauncherEvent, type Settings, type State, type UpdateInfo } from './bridge';
import { BookIcon, CheckIcon, ChevronIcon, CopyIcon, FriendsIcon, HomeIcon, LibraryIcon, SlidersIcon } from './icons';
import { FriendsDrawer, useFriends } from './Friends';
import { GuildCompassSpinner, GuildCorners, SharpnessGauge, WaxSeal } from './GuildArt';
import { Home } from './Home';
import { Library } from './Library';
import { WikiPage } from './Wiki';
import { GameControlsPage, GameSettingsPage, SettingsPage } from './SettingsPage';
import { clock, copyLabel, gameName, hours } from './format';
import { setGameOpen, startNavigation } from './gamepad';
import { clearGameArt } from './gameArtCache';
import { leave } from './rise';
import { GuildMark } from './BoxArt';

type Screen = 'hub' | 'hall' | 'home' | 'library' | 'wiki' | 'settings' | 'game' | 'controls';
type Verify = { phase: 'reading' | 'checking' | 'preparing' | 'copying' | 'done' | 'failed'; progress: number; file: string; game?: Game; message?: string };

function verifyLabel(phase: Verify['phase'], progress: number): string {
  const percent = `${Math.round(progress * 100)}%`;
  switch (phase) {
    case 'reading': return 'Reading the disc';
    case 'preparing': return 'Preparing the game from your disc';
    case 'copying': return `Copying the disc image · ${percent}`;
    default: return 'Checking the game program';
  }
}
type Launch = { phase: 'checking' | 'starting' | 'running' | 'exited' | 'failed'; startedAt: number; seconds?: number; message?: string };

const spring = { type: 'spring' as const, stiffness: 380, damping: 30 };
const titles: Record<Screen, string> = {
  hub: 'Project hub', home: 'Base Camp', hall: 'Gathering Hall',
  library: 'Guild Library',
  wiki: "Hunter's Notes",
  settings: 'Settings',
  game: 'Game Settings',
  controls: 'Controls',
};
const PRIMARY_TABS: Screen[] = ['hub', 'home', 'library', 'wiki', 'hall', 'settings'];

function Toast({ text }: { text: string | null }) {
  return (
    <AnimatePresence>
      {text && (
        <motion.div
          key={text}
          className="toast"
          role="status"
          initial={{ opacity: 0, y: 20, x: '-50%' }}
          animate={{ opacity: 1, y: 0, x: '-50%' }}
          exit={{ opacity: 0, y: 14, x: '-50%' }}
          transition={spring}
        >
          <span className="toast-dot" /> {text}
        </motion.div>
      )}
    </AnimatePresence>
  );
}

function Steps({ items, current }: { items: string[]; current: number }) {
  return (
    <div className="steps">
      {items.map((label, i) => (
        <div key={label} className={'step' + (i < current ? ' done' : i === current ? ' now' : '')}>
          <span className="b">{i < current && <CheckIcon size={12} color="#181109" width={3.4} />}</span>
          {label}
        </div>
      ))}
    </div>
  );
}

export default function App() {
  const [state, setState] = useState<State | null>(null);
  const [openSection, setOpenSection] = useState<'' | 'online' | 'achievements'>('');
  const [screen, setScreen] = useState<Screen>(() => location.pathname.endsWith('/BaseCamp.html') || new URLSearchParams(location.search).has('demo') ? (location.hash === '#hall' ? 'hall' : location.hash === '#library' ? 'library' : location.hash === '#wiki' ? 'wiki' : location.hash === '#settings' ? 'settings' : 'hub') : 'home');
  const [friendsOpen, setFriendsOpen] = useState(false);
  const [profileOpen, setProfileOpen] = useState(false);
  const [toast, setToast] = useState<string | null>(null);
  const [verify, setVerify] = useState<Verify | null>(null);
  const [launch, setLaunch] = useState<Launch | null>(null);
  const [launchAside, setLaunchAside] = useState(false);
  const gameRunning = !!launch && launch.phase !== 'exited' && launch.phase !== 'failed';
  const [now, setNow] = useState(Date.now());
  const mainRef = useRef<HTMLElement>(null);
  const [padMode, setPadMode] = useState(false);
  const [update, setUpdate] = useState<UpdateInfo | null>(null);
  const [slowCard, setSlowCard] = useState<{ used: string; better: string } | null>(null);
  const [updating, setUpdating] = useState<{ phase: string; progress: number; message?: string } | null>(null);
  const [artFetch, setArtFetch] = useState<{ running: boolean; targetDiscId: string; title?: string; done?: number; total?: number; error?: string }>({
    running: false,
    targetDiscId: '',
  });
  const toastTimer = useRef<number>(0);

  const say = useCallback((text: string) => {
    setToast(null);
    window.clearTimeout(toastTimer.current);
    requestAnimationFrame(() => setToast(text));
    toastTimer.current = window.setTimeout(() => setToast(null), 2400);
  }, []);

  useEffect(() => { api.mhf_getState().then(setState); }, []);
  const friends = useFriends(state, !!launch && (launch.phase === 'starting' || launch.phase === 'running'), say, setState);
  useEffect(() => { api.mhf_updateInfo().then((u) => { if (u) setUpdate(u); }); }, []);
  const android = state?.platform === 'android';
  const checkApk = android && (state?.settings.checkUpdates ?? true);
  const version = state?.version ?? '';
  useEffect(() => { if (checkApk) newerApk(version).then((u) => { if (u) setUpdate(u); }); }, [checkApk, version]);
  useEffect(() => startNavigation(setPadMode), []);
  useEffect(() => setGameOpen(launch?.phase === 'starting' || launch?.phase === 'running'), [launch?.phase]);

  useEffect(() => onEvent((e: LauncherEvent) => {
    switch (e.type) {
      case 'state': setState(e.state); break;
      case 'verify': setVerify({ phase: e.phase, progress: e.progress, file: e.file }); break;
      case 'verified':
        setVerify((v) => ({ phase: 'done', progress: 1, file: v?.file ?? '', game: e.game }));
        break;
      case 'verifyFailed':
        setVerify((v) => ({ phase: 'failed', progress: 0, file: v?.file ?? '', message: e.message }));
        break;
      case 'launch':

        setLaunch((l) => ({ phase: e.phase, startedAt: e.phase === 'running' ? Date.now() : l?.startedAt ?? Date.now() }));
        break;
      case 'exited':
        setSlowCard(e.slowCard && e.fastCard ? { used: e.slowCard, better: e.fastCard } : null);
        setLaunchAside(false);
        setLaunch((l) => (l ? { ...l, phase: 'exited', seconds: e.seconds } : l));
        window.setTimeout(() => setLaunch(null), 2600);
        break;
      case 'update': setUpdate({ version: e.version, page: e.page, size: e.size }); break;
      case 'updateProgress': setUpdating({ phase: e.phase, progress: e.progress }); break;
      case 'updateReady':
        setUpdate(null);
        setUpdating({ phase: 'ready', progress: 1 });
        break;
      case 'updateFailed':
        setUpdating({ phase: 'failed', progress: 0, message: e.message });
        break;
      case 'launchFailed':
        setLaunchAside(false);
        setLaunch((l) => ({ phase: 'failed', startedAt: l?.startedAt ?? Date.now(), message: e.message }));
        break;
      case 'artFetchProgress':
        setArtFetch((cur) => ({ ...cur, running: true, title: e.title, done: e.done, total: e.total, error: undefined }));
        break;
      case 'artFetchDone': {
        setArtFetch({ running: false, targetDiscId: '', error: e.autoFetch ? undefined : e.error });
        const totalArt = e.covers + e.banners;
        if (e.autoFetch) {
          if (totalArt > 0) { say('Artwork downloaded'); }
          else if (e.errorCode === 'unauthorized') { say('SteamGridDB API key was rejected'); }
        } else if (totalArt > 0) {
          const parts: string[] = [];
          if (e.covers > 0) parts.push(`${e.covers} ${e.covers === 1 ? 'cover' : 'covers'}`);
          if (e.banners > 0) parts.push(`${e.banners} ${e.banners === 1 ? 'banner' : 'banners'}`);
          say(`Downloaded ${parts.join(' and ')}`);
        } else if (e.error) {
          say(e.error);
        } else if (e.skipped > 0) {
          say('All copies already have artwork');
        }
        break;
      }
    }
  }), [say]);

  useEffect(() => {
    if (launch?.phase !== 'running') return;
    setNow(Date.now());
    const t = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(t);
  }, [launch?.phase]);

  useEffect(() => {
    mainRef.current?.scrollTo({ top: 0 });
  }, [screen]);

  // B / Escape closes the topmost layer.
  useEffect(() => {
    const back = () => {
      if (verify && (verify.phase === 'done' || verify.phase === 'failed')) setVerify(null);
      else if (launch && (launch.phase === 'failed' || launch.phase === 'exited')) setLaunch(null);
      else if (launch?.phase === 'running' && !launchAside) setLaunchAside(true);
      else if (profileOpen) setProfileOpen(false);
      else if (friendsOpen) setFriendsOpen(false);
      else if (screen === 'controls') setScreen('game');
      else if (screen !== 'home') setScreen('home');
    };
    window.addEventListener('mhf-back', back);
    return () => window.removeEventListener('mhf-back', back);
  }, [verify, launch, launchAside, profileOpen, friendsOpen, screen]);

  // LB / RB shoulder buttons cycle primary Guild tabs when no modal/drawer is open.
  useEffect(() => {
    const cycle = (e: Event) => {
      const delta = (e as CustomEvent<number>).detail ?? 1;
      if (verify || launch || friendsOpen || profileOpen) return;
      setScreen((cur) => {
        const idx = PRIMARY_TABS.indexOf(cur);
        if (idx === -1) return 'home';
        return PRIMARY_TABS[(idx + delta + PRIMARY_TABS.length) % PRIMARY_TABS.length];
      });
    };
    window.addEventListener('mhf-tab-cycle', cycle);
    return () => window.removeEventListener('mhf-tab-cycle', cycle);
  }, [verify, launch, friendsOpen, profileOpen]);

  if (!state) return <div className="app"><div className="guild-backdrop" /></div>;

  const go = (s: Screen, section: '' | 'online' | 'achievements' = '') => {
    setOpenSection(section);
    setScreen(s);
    setProfileOpen(false);
  };
  const openGame = (game: Game, to: Screen) => api.mhf_selectGame(game.discId).then((s) => { setState(s); go(to); });
  const removeCopy = (id: string) => {
    const g = state.games.find((g) => g.id === id || g.discId === id);
    if (g) clearGameArt(g.discId);
    api.mhf_removeGame(id).then((s) => { setState(s); say('Copy removed from the library'); });
  };
  const setSettings = (s: Partial<Settings>) => {
    setState({ ...state, settings: { ...state.settings, ...s } });
    api.mhf_setSettings(s).then(setState);
  };
  const startUpdate = async () => {
    if (android) { window.location.href = update?.page ?? ''; return; }
    setUpdating({ phase: 'downloading', progress: 0 });
    try {
      const result = await api.mhf_installUpdate();
      if (!result.started) {
        setUpdating({ phase: 'failed', progress: 0, message: 'The update cannot start while a game is running or a copy is being added.' });
      }
    } catch {
      setUpdating({ phase: 'failed', progress: 0, message: 'The launcher could not start the update. Try again.' });
    }
  };
  const setGameArt = (discId: string, kind: 'cover' | 'banner', dataUrl: string) => {
    api.mhf_setGameArt(discId, kind, dataUrl).then((s) => {
      clearGameArt(discId, kind);
      setState(s);
      const game = s.games.find((g) => g.discId === discId);
      const stored = kind === 'cover' ? game?.hasCover : game?.hasBanner;
      if (!dataUrl) say('Artwork removed');
      else if (!stored) { say('Could not save the picture'); }
      else { say(kind === 'cover' ? 'Cover saved' : 'Banner saved'); }
    });
  };
  const fetchArt = async (discId: string, overwrite: boolean) => {
    setArtFetch({ running: true, targetDiscId: discId, error: undefined });
    try {
      const result = await api.mhf_fetchGameArt(discId, overwrite);
      if (!result.started) {
        const msg = result.error ?? 'Could not start artwork download.';
        setArtFetch({ running: false, targetDiscId: '', error: msg });
        say(msg);
      }
    } catch {
      const msg = 'Could not start artwork download.';
      setArtFetch({ running: false, targetDiscId: '', error: msg });
      say(msg);
    }
  };
  const addCopy = () => { setProfileOpen(false); api.mhf_addGame(); };
  const locateExe = () => api.mhf_pickExecutable().then((s) => { setState(s); if (s.executable.found) { say('Executable found'); } });
  const copyCode = () => api.mhf_copyText(friends.code).then(() => say('Friend code copied'));
  const play = () => {
    const game = selectedGame(state);
    if (!game) return;
    if (gameRunning) {
      say('The game is already running');
      return;
    }
    setLaunch({ phase: 'checking', startedAt: Date.now() });
    api.mhf_play(game.id);
  };
  const join = (adhocServer: string, adhocRoom: string) => {
    if (!selectedGame(state)) {
      say('Add your copy of the game first');
      return;
    }
    if (gameRunning) {
      say('Close the game first: it joins a room when it starts');
      return;
    }
    setFriendsOpen(false);
    api.mhf_setSettings({ adhocServer, adhocRoom }).then((s) => {
      setState(s);
      play();
    });
  };
  const waiting = friends.requests.length + friends.invites.length;
  const online = friends.friends.filter((f) => {
    const p = friends.presence[f.key];
    return p && Date.now() - p.seen < 3 * 60 * 1000;
  }).length;

  const nav: { id: Screen | 'friends'; label: string; shortLabel: string; icon: React.ReactNode; badge?: { text: string; hot?: boolean } }[] = [
    { id: 'hub', label: 'Hub', shortLabel: 'Hub', icon: <HomeIcon size={20} /> },
    { id: 'home', label: 'Play', shortLabel: 'Play', icon: <span aria-hidden="true">▶</span> },
    { id: 'library', label: 'Library', shortLabel: 'Library', icon: <LibraryIcon size={20} /> },
    { id: 'wiki', label: "Hunter's Notes", shortLabel: "Hunter's Notes", icon: <BookIcon size={20} /> },
    {
      id: 'hall', label: 'Gathering Hall', shortLabel: 'Gathering Hall', icon: <FriendsIcon size={20} />,
    },
    { id: 'settings', label: 'Settings', shortLabel: 'Settings', icon: <SlidersIcon size={20} /> },
  ];
  const activeNav = friendsOpen ? 'friends' : (screen === 'game' || screen === 'controls' ? 'home' : screen);
  const launchStep = launch ? { checking: 0, starting: 1, running: 3, exited: 3, failed: 0 }[launch.phase] : 0;

  return (
    <MotionConfig reducedMotion="user">
      <div className={'app camp view-'+screen + (padMode ? ' pad-mode' : '')}>
        <div className="guild-backdrop" aria-hidden="true" />

        {/* Authentic Capcom Mahogany / Dark-Timber Top Breadcrumb Strip + Woven Trim */}
        <header className="mh-topbar">
          <div className="mh-topbar-inner">
            <div className="mh-bc-left">
              <button className="mh-brand-btn" onClick={() => go('hub')} title="Project hub">
                <GuildMark/>
                <span className="mh-brand-word">MHFOREVER</span>
              </button>

            </div>

            <nav className="wilds-rail" aria-label="Main">
            <div className="wilds-tabs">
              {nav.map((n) => {
                const active = activeNav === n.id;
                return (
                  <button
                    key={n.id}

                    className={'wilds-tab' + (active ? ' on' : '')}
                    onClick={() => {
                      if (n.id === 'friends') {
                        setFriendsOpen(true);
                        setProfileOpen(false);
                      } else {
                        go(n.id);
                      }
                    }}
                    aria-label={n.label}
                    aria-current={active ? 'page' : undefined}
                    title={n.label}
                  >
                    <span className="wilds-tab-icon">{n.icon}</span>
                    <span className="wilds-tab-tag">{n.shortLabel}{n.id === 'settings' && update && <i className="newPatch" title="Update available"/>}</span>
                    {n.badge && <span className={'wilds-tab-pip' + (n.badge.hot ? ' hot' : '')}>{n.badge.text}</span>}
                  </button>
                );
              })}
            </div>

            </nav>
<div className="mh-bc-right">
              <button
                className="mh-hall-pill"

                onClick={() => { setFriendsOpen(true); setProfileOpen(false); }}
                title="Open Friends"
              >
                <FriendsIcon size={15} />
                <span>Friends</span>
                {waiting > 0 ? <span className="mh-pill-count hot">{waiting}</span> : online > 0 ? <span className="mh-pill-count live">● {online}</span> : null}
              </button>

              <div style={{ position: 'relative' }}>
                <button
                  className={'mh-guild-card-btn' + (profileOpen ? ' open' : '')}

                  onClick={() => {

                    setProfileOpen(!profileOpen);
                  }}
                  aria-label="Your Guild Card"
                  aria-expanded={profileOpen}
                >
                  <span className="avatar">{state.pseudonym.slice(0, 1).toUpperCase()}<span className="online" /></span>
                  <span className="profile-name"><b>{state.pseudonym}</b><span>Guild Card</span></span>
                  <span className="chev"><ChevronIcon /></span>
                </button>
                <AnimatePresence>
                  {profileOpen && (
                    <motion.div
                      className="pmenu"
                      role="menu"
                      data-nav-scope
                      initial={{ opacity: 0, y: -6, scale: 0.97 }}
                      animate={{ opacity: 1, y: 0, scale: 1 }}
                      exit={{ opacity: 0, y: -5, scale: 0.98 }}
                      transition={{ duration: 0.14 }}
                    >
                      <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
                        <span className="avatar" style={{ width: 44, height: 44, fontSize: 17 }}>{state.pseudonym.slice(0, 1).toUpperCase()}</span>
                        <div style={{ display: 'flex', flexDirection: 'column', gap: 2 }}>
                          <span style={{ fontFamily: 'var(--display)', fontWeight: 800, fontSize: 17, color: 'var(--brass-light)' }}>{state.pseudonym}</span>
                          <span className="muted" style={{ fontSize: 12.5 }}>{state.retroAchievements?.signedIn
                            ? `RetroAchievements · ${state.retroAchievements.displayName || state.retroAchievements.user}`
                            : 'Local Guild Card · No account'}</span>
                        </div>
                      </div>
                      <span className="eyebrow" style={{ fontSize: 10.5 }}>Guild Friend Code</span>
                      <div className="code-box">
                        <span className="code">{friends.code}</span>
                        <button className="copy" onClick={copyCode} aria-label="Copy friend code" data-nav-default><CopyIcon /> Copy</button>
                      </div>
                      <div style={{ display: 'flex', flexDirection: 'column', gap: 2, borderTop: '1px solid var(--line)', paddingTop: 8 }}>
                        <button className="menu-item" onClick={() => go('settings')}>Workshop &amp; Settings</button>
                        <button className="menu-item" onClick={() => { setProfileOpen(false); api.mhf_exportIdentity().then((r) => r.saved && say('Identity backup saved')); }}>Back up my identity</button>
                      </div>
                    </motion.div>
                  )}
                </AnimatePresence>
              </div>
            </div>
          </div>
          <div className="mh-woven-trim" aria-hidden="true" />
        </header>

        {/* Body Stage: MH Wilds Left Stamped Square Leather Tabs + Main Viewport */}
        <div className="mh-body">


          <main aria-label={titles[screen]} ref={mainRef} className="main">
            {update && !updating && screen === 'settings' && (
              <motion.div className="update-bar" initial={{ opacity: 0, y: -6 }} animate={{ opacity: 1, y: 0 }}>
                <span><b>MHForever {update.version}</b> is available{update.size > 0 ? ` (${Math.round(update.size / 1048576)} MB)` : ''}.</span>
                <button className="ghost mid" onClick={startUpdate}>{android ? 'Download' : 'Update now'}</button>
              </motion.div>
            )}

            {slowCard && !gameRunning && (
              <motion.div className="update-bar" role="status" initial={{ opacity: 0, y: -6 }} animate={{ opacity: 1, y: 0 }}>
                {state.settings.graphicsCard === 'high'
                  ? <span>The game still ran on <b>{slowCard.used}</b>. If the monitor is connected to the motherboard, connect it to the graphics card.</span>
                  : <span>The game ran on <b>{slowCard.used}</b>. This PC also has a faster card, <b>{slowCard.better}</b>.</span>}
                <span className="bar-actions">
                  {state.settings.graphicsCard === 'high'
                    ? <button className="ghost mid" onClick={() => setSlowCard(null)}>Close</button>
                    : <>
                      <button className="ghost mid" onClick={() => { setSlowCard(null); setSettings({ graphicsCard: 'low' }); }}>Keep it</button>
                      <button className="ghost mid" onClick={() => { setSlowCard(null); setSettings({ graphicsCard: 'high' }); say('The games use the faster card from the next start'); }}>Use the faster card</button>
                    </>}
                </span>
              </motion.div>
            )}

            <AnimatePresence mode="wait">
              <motion.div
                key={screen}
                className="screen-wrap"
                initial={{ opacity: 0 }}
                animate={{ opacity: 1 }}
                exit={leave}
                transition={{ duration: 0.12 }}
              >
                {screen === 'hub' && <ProjectHub onPlay={()=>go('home')} onHall={()=>go('hall')} onLibrary={()=>go('library')}/>}
                {(screen === 'home' || screen === 'hall') && (
                  <Home friends={friends} onFriends={()=>setFriendsOpen(true)} onJoin={join} playing={gameRunning} hall={screen==='hall'} onLibrary={()=>go('library')} state={state} onPlay={play} onAddCopy={addCopy} onLocateExecutable={locateExe} onSettings={() => go('game')}
                    onSelectCopy={async (discId) => {
                      const updated = await api.mhf_selectGame(discId);
                      setState(updated);
                      if (selectedGame(updated)?.discId !== discId) throw new Error('Game selection failed');
                    }}
                    onOnlineSettings={() => go('settings', 'online')} onAccountSettings={() => go('settings', 'achievements')} onRoom={(adhocRoom, adhocServer) => setSettings(adhocServer ? { adhocRoom, adhocServer } : { adhocRoom })}
                    onCopy={(text, label) => api.mhf_copyText(text).then((ok) => say(ok ? `${label} copied` : 'Clipboard unavailable'), () => say('Clipboard unavailable'))} />
                )}
                {screen === 'library' && <Library games={state.games} onAddCopy={addCopy} selectedDisc={selectedGame(state)?.discId ?? ''} useCustomArt={state.settings.useCustomArt ?? true} showGameIcon={state.settings.showGameIcon ?? true} onOpen={(g) => openGame(g, 'home')}
                  playing={launch?.phase === 'starting' || launch?.phase === 'running'} onSettings={(g) => openGame(g, 'game')} onControls={(g) => openGame(g, 'controls')} onRemove={(g) => removeCopy(g.discId)} />}
                {screen === 'wiki' && <WikiPage onLibrary={()=>go('library')} games={state.games} selectedDisc={state.selectedDisc} />}
                {screen === 'settings' && (
                  <SettingsPage
                    openSection={openSection}
                    state={state}
                    onChange={setSettings}
                    onGameArt={setGameArt}
                    artFetch={artFetch}
                    onFetchArt={fetchArt}
                    say={say}
                    padMode={padMode}
                    onPseudonym={(n) => api.mhf_setPseudonym(n).then((s) => { setState(s); say('Name saved'); })}
                    onCopyCode={copyCode}
                    friendCode={friends.code}
                    onSavesFolder={(backToDefault) => api.mhf_savesFolder(backToDefault ? 'default' : '').then((r) => {
                      setState(r.state);
                      if (r.error) say(r.error);
                      else if (r.picked) say(r.copied ? `Saves folder changed, saves of ${r.copied} game${r.copied === 1 ? '' : 's'} copied` : 'Saves folder changed');
                    })}
                  />
                )}
                {screen === 'game' && (
                  <GameSettingsPage
                    state={state}
                    onChange={setSettings}
                    onChangeCopy={addCopy}
                    onRemoveCopy={removeCopy}
                    onLocateExecutable={locateExe}
                    onState={setState}
                    say={say}
                    onControls={() => go('controls')}
                    onBack={() => go('home')}
                  />
                )}
                {screen === 'controls' && <GameControlsPage state={state} onChange={setSettings} onBack={() => go('game')} />}
              </motion.div>
            </AnimatePresence>
          </main>
        </div>

        {/* Friends drawer */}
        <AnimatePresence>
          {friendsOpen && (
            <>
              <motion.div className="scrim" onClick={() => { setFriendsOpen(false); }} initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }} aria-hidden="true" />
              <FriendsDrawer model={friends} state={state} playing={!!launch && launch.phase !== 'exited' && launch.phase !== 'failed'}
                onClose={() => { setFriendsOpen(false); }} onCopy={(text, what) => api.mhf_copyText(text).then(() => say(`${what} copied`))}
                onJoin={join} />
            </>
          )}
        </AnimatePresence>

        {/* Verify a copy (with Sharpness Gauge & Wax Seal) */}
        <AnimatePresence>
          {verify && (
            <motion.div className="overlay" role="dialog" aria-label="Adding your copy" data-nav-scope initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }}>
              <div className="glass overlay-panel">
                <GuildCorners size={24} />
                {verify.phase === 'done' && verify.game ? (
                  <>
                    <motion.div initial={{ scale: 0.4, opacity: 0 }} animate={{ scale: 1, opacity: 1 }} transition={{ type: 'spring', stiffness: 280, damping: 16 }}>
                      <WaxSeal variant={!verify.game.notice && verify.game.supported ? 'verified' : 'warn'} size={94} />
                    </motion.div>
                    <h2>{verify.game.supported ? copyLabel(verify.game.verification) : 'Recognised, not supported yet'}</h2>
                    <p className="muted" style={{ margin: 0, maxWidth: 440, lineHeight: 1.55 }}>
                      {gameName(verify.game)} · {verify.game.region} · {verify.game.discId} v{verify.game.version}
                      {verify.game.notice && verify.game.supported && <><br />{verify.game.notice}</>}
                      {!verify.game.supported && <><br />This region is planned but not playable yet.</>}
                    </p>
                    <div className="row-wrap" style={{ justifyContent: 'center' }}>
                      {verify.game.supported && <button className="play" onClick={() => { setVerify(null); go('home'); }} data-nav-default>Select game</button>}
                      {!verify.game.supported && <button className="ghost" onClick={() => setVerify(null)} data-nav-default>Close</button>}
                    </div>
                  </>
                ) : verify.phase === 'failed' ? (
                  <>
                    <WaxSeal variant="warn" size={94} />
                    <h2>That file can&apos;t be used</h2>
                    <p className="muted" style={{ margin: 0, maxWidth: 440, lineHeight: 1.55 }}>{verify.message}</p>
                    <div className="row-wrap" style={{ justifyContent: 'center' }}>
                      <button className="play" onClick={() => { setVerify(null); addCopy(); }} data-nav-default>Choose another file</button>
                      <button className="ghost" onClick={() => setVerify(null)}>Cancel</button>
                    </div>
                  </>
                ) : (
                  <>
                    <GuildCompassSpinner size={92} />
                    <h2>Inspecting Your Copy</h2>
                    <SharpnessGauge percent={verify.progress * 100} label={`${verify.file} · ${verifyLabel(verify.phase, verify.progress)}`} />
                  </>
                )}
              </div>
            </motion.div>
          )}
        </AnimatePresence>

        {/* Launch (Quest Departure Overlay) */}
        <AnimatePresence>
          {launch && !(launchAside && launch.phase === 'running') && (
            <motion.div className="overlay" role="dialog" aria-label="Starting the game" data-nav-scope initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }}>
              <div className="glass overlay-panel">
                <GuildCorners size={24} />
                {launch.phase === 'failed' ? (
                  <>
                    <WaxSeal variant="warn" size={94} />
                    <h2>The game couldn&apos;t start</h2>
                    <p className="muted" style={{ margin: 0, maxWidth: 480, lineHeight: 1.55, whiteSpace: 'pre-line', userSelect: 'text' }}>{launch.message}</p>
                    <button className="ghost" onClick={() => setLaunch(null)} data-nav-default>Close</button>
                  </>
                ) : launch.phase === 'running' ? (
                  <>
                    <motion.div initial={{ scale: 0.45 }} animate={{ scale: 1 }} transition={{ type: 'spring', stiffness: 280, damping: 16 }}>
                      <WaxSeal variant="quest" size={94} />
                    </motion.div>
                    <h2>Hunt Underway</h2>
                    <span className="timer">{clock(Math.max(0, (now - launch.startedAt) / 1000))}</span>
                    <p className="muted" style={{ margin: 0 }}>You can keep using Hunter&apos;s Notes or your Library while playing.</p>
                    <button className="ghost mid" onClick={() => setLaunchAside(true)} data-nav-default>Return to Launcher</button>
                  </>
                ) : launch.phase === 'exited' ? (
                  <>
                    <motion.div initial={{ scale: 0.45 }} animate={{ scale: 1 }} transition={{ type: 'spring', stiffness: 280, damping: 16 }}>
                      <WaxSeal variant="verified" size={94} />
                    </motion.div>
                    <h2>Good Hunt</h2>
                    <p className="muted" style={{ margin: 0 }}>Session time: {hours(launch.seconds ?? 0)}</p>
                  </>
                ) : (
                  <>
                    <GuildCompassSpinner size={92} />
                    <h2>Preparing Departure</h2>
                    <Steps items={['Checking your files', 'Starting the game', 'Opening the window']} current={launchStep} />
                  </>
                )}
              </div>
            </motion.div>
          )}
        </AnimatePresence>

        {launch?.phase === 'running' && launchAside && (
          <button className="running-badge" onClick={() => setLaunchAside(false)} title="Show the game's session">
            <span className="running-dot" /> HUNTING · {clock(Math.max(0, (now - launch.startedAt) / 1000))}
          </button>
        )}
        <Toast text={toast} />
        <AnimatePresence>
          {updating && (
            <motion.div className="overlay" role="dialog" aria-modal="true" initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }}>
              <div className="glass update-box">
                <GuildCorners size={22} />
                <h2>
                  {updating.phase === 'failed' ? 'Update Failed' : updating.phase === 'ready' ? 'Restarting MHForever' : `Updating to ${update?.version ?? 'Latest'}`}
                </h2>
                <p className="muted" style={{ margin: 0 }}>
                  {updating.phase === 'downloading' && 'Downloading release archive from GitHub.'}
                  {updating.phase === 'verifying' && 'Checking SHA-256 checksum against the release.'}
                  {updating.phase === 'installing' && 'Replacing program files. Your saves and settings stay untouched.'}
                  {updating.phase === 'ready' && 'The new version is installed and opens in a moment.'}
                  {updating.phase === 'failed' && updating.message}
                </p>
                {updating.phase !== 'failed' && (
                  <SharpnessGauge compact percent={(updating.phase === 'downloading' ? updating.progress : 1) * 100} label={updating.phase.toUpperCase()} />
                )}
                {updating.phase === 'failed' && (
                  <div className="row-wrap">
                    {update && <button className="ghost mid" onClick={startUpdate}>Retry update</button>}
                    <button className="ghost mid" onClick={() => setUpdating(null)}>Close</button>
                  </div>
                )}
              </div>
            </motion.div>
          )}
        </AnimatePresence>
        {padMode && (
          <div className="pad-hint" aria-hidden="true">
            <span><kbd>A</kbd>Select</span>
            <span><kbd>LB/RB</kbd>Tabs</span>
            {screen === 'library' && state.games.length > 0 && <span><kbd>Y</kbd>Options</span>}
            <span><kbd>B</kbd>Back</span>
          </div>
        )}
      </div>
    </MotionConfig>
  );
}
