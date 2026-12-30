import './rooms.css';
import { useEffect, useLayoutEffect, useRef, useState, type MouseEvent as ReactMouseEvent } from 'react';
import { createPortal } from 'react-dom';
import { AnimatePresence, motion } from 'motion/react';
import type { Game } from './bridge';
import { BoxArt } from './BoxArt';


import { setOpenMenu } from './gamepad';
import { AlertIcon, PlusIcon } from './icons';
import { rise } from './rise';
import { copyLabel, gameName } from './format';

function GameStamp({
  game,
  selected,
  useCustomArt,
  showGameIcon,
  onOpen,
  onMenu,
}: {
  game: Game;
  selected: boolean;
  useCustomArt: boolean;
  showGameIcon: boolean;
  onOpen: () => void;
  onMenu: (x: number, y: number) => void;
}) {


  const platformTag = (game.platform ?? 'psp').toUpperCase();


  const openMenu = (e: ReactMouseEvent) => {
    e.preventDefault();
    e.stopPropagation();
    onMenu(e.clientX, e.clientY);
  };

  return (
    <div className={selected?"stampbox current":"stampbox"} onContextMenu={openMenu}>
      <motion.button
        className={'wilds-stamp' + (selected ? ' selected' : '')}
        {...rise(0.04)}
        onClick={onOpen}
      >
        <div className="stamp-art">
          <BoxArt game={game} custom={useCustomArt}/>
          {showGameIcon && game.iconUrl && /^data:image\/(png|jpeg|webp);base64,/.test(game.iconUrl) && (
            <img
              key={`${game.discId}-icon`}
              className="stamp-disc-icon"
              src={game.iconUrl}
              alt=""
              draggable={false}
              decoding="async"
              onLoad={(e) => { e.currentTarget.hidden = false; }}
              onError={(e) => { e.currentTarget.hidden = true; }}
            />
          )}
        </div>

        <div className="stamp-foot">
          <b>{game.title}</b>
          {(!game.supported || game.notice) && <span className="stamp-status warn"><AlertIcon size={10}/>{game.supported?copyLabel(game.verification):'Unsupported'}</span>}
          <div className="stamp-sub">
            <span>{platformTag} · {game.region}</span>

          </div>
        </div>
      </motion.button>

      <button
        className="shelfTools"

        aria-label={`Manage ${gameName(game)}`}
        title="Game settings, controls and removal"
        onClick={(e) => { const r = e.currentTarget.getBoundingClientRect(); onMenu(r.left, r.bottom + 6); }}
      >
        Manage
      </button>
    </div>
  );
}

function CardMenu({ game, at, playing, onSettings, onControls, onRemove, onClose }: {
  game: Game; at: { x: number; y: number }; playing: boolean; onSettings: () => void; onControls: () => void; onRemove: () => void; onClose: () => void;
}) {
  const [asking, setAsking] = useState(false);
  const box = useRef<HTMLDivElement>(null);
  const close = useRef(onClose);
  close.current = onClose;
  useLayoutEffect(() => {
    const el = box.current;
    if (!el) return;
    el.style.left = `${Math.max(12, Math.min(at.x, window.innerWidth - el.offsetWidth - 12))}px`;
    el.style.top = `${Math.max(12, Math.min(at.y, window.innerHeight - el.offsetHeight - 12))}px`;
  }, [at, asking]);
  useEffect(() => {
    const before = document.activeElement as HTMLElement | null;
    const gone = () => close.current();
    setOpenMenu(gone);
    window.addEventListener('resize', gone);
    return () => {
      setOpenMenu(null);
      window.removeEventListener('resize', gone);
      if (before?.isConnected) before.focus({ preventScroll: true });
    };
  }, []);
  useEffect(() => { box.current?.querySelector<HTMLElement>('[data-nav-default]')?.focus({ preventScroll: true }); }, [asking]);
  const ownCopy = /[\\/]games[\\/][^\\/]+[\\/]image\.iso$/i.test(game.isoPath);
  return (
    <>
      <div className="card-menu-scrim" onClick={onClose} onContextMenu={(e) => { e.preventDefault(); onClose(); }} />
      <motion.div ref={box} className="card-menu" role="menu" aria-label={gameName(game)} data-nav-scope
        initial={{ opacity: 0, scale: 0.96 }} animate={{ opacity: 1, scale: 1 }} exit={{ opacity: 0, scale: 0.97 }} transition={{ duration: 0.14 }}>
        <div className="card-menu-title"><b>{gameName(game)}</b><span>{game.region} · {game.discId}</span></div>
        {asking ? (
          <>
            <p>{ownCopy ? 'MHForever deletes its own copy of the ISO. The file you added it from, your saves and your settings stay.' : 'Your file, your saves and your settings stay where they are.'}</p>
            <button className="menu-item danger" role="menuitem" onClick={onRemove}>Remove</button>
            <button className="menu-item" role="menuitem" data-nav-default onClick={() => setAsking(false)}>Cancel</button>
          </>
        ) : (
          <>
            <button className="menu-item" role="menuitem" data-nav-default onClick={onSettings}>Game settings</button>
            <button className="menu-item" role="menuitem" onClick={onControls}>Controls</button>
            <button className="menu-item danger" role="menuitem" disabled={playing} title={playing ? 'Close the game first' : undefined} onClick={() => setAsking(true)}>Remove from library</button>
          </>
        )}
      </motion.div>
    </>
  );
}

export function Library({ games, selectedDisc, useCustomArt, showGameIcon, playing, onAddCopy, onOpen, onSettings, onControls, onRemove }: {
  games: Game[]; selectedDisc: string; useCustomArt: boolean; showGameIcon: boolean; playing: boolean; onAddCopy: () => void; onOpen: (game: Game) => void; onSettings: (game: Game) => void; onControls: (game: Game) => void; onRemove: (game: Game) => void;
}) {
  const [menu, setMenu] = useState<{ game: Game; x: number; y: number } | null>(null);
  const [filter,setFilter]=useState('All');
  const platforms=Array.from(new Set(games.map(g=>(g.platform??'psp').toUpperCase())));
  const choice=platforms.includes(filter)?filter:'All';
  const shown=games.filter(g=>choice==='All'||(g.platform??'psp').toUpperCase()===choice);
  return (
    <section className="caseRoom">
      <motion.div className="journal-header" {...rise(0)}>
        <div>

          <h2>Game library</h2>

        </div>
        <nav aria-label="Filter by platform">{['All',...platforms].map(p=><button key={p} aria-pressed={choice===p} onClick={()=>setFilter(p)}>{p}</button>)}</nav>
        <button className="inkLink" onClick={onAddCopy} data-nav-default={games.length===0 ? "" : undefined}><PlusIcon size={18}/> Add copy</button>
      </motion.div>

      <div className="stamp-grid">
        {!games.length&&<p>Add a game copy to start your collection.</p>}
        {shown.map((g) => (
          <GameStamp
            key={g.id + g.discId}
            game={g}
            selected={g.discId === selectedDisc}
            useCustomArt={useCustomArt}
            showGameIcon={showGameIcon}
            onOpen={() => onOpen(g)}
            onMenu={(x, y) => setMenu({ game: g, x, y })}
          />
        ))}

      </div>

      {createPortal(
        <AnimatePresence>
          {menu && <CardMenu key={menu.game.discId} game={menu.game} at={menu} playing={playing} onClose={() => setMenu(null)}
            onSettings={() => { setMenu(null); onSettings(menu.game); }} onControls={() => { setMenu(null); onControls(menu.game); }}
            onRemove={() => { setMenu(null); onRemove(menu.game); }} />}
        </AnimatePresence>, document.body)}
    </section>
  );
}
