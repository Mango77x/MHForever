import { useEffect, useLayoutEffect, useRef, useState, type MouseEvent as ReactMouseEvent } from 'react';
import { createPortal } from 'react-dom';
import { AnimatePresence, motion } from 'motion/react';
import type { Game } from './bridge';
import { CardScenery, cardBorderColor, cardSky, gameAccent, useImageAccent } from './GameArt';
import { useGameArt } from './gameArtCache';
import { setOpenMenu } from './gamepad';
import { AlertIcon, PlusIcon } from './icons';
import { rise } from './rise';
import { copyLabel, gameName } from './format';

function GameCard({ game, selected, useCustomArt, showGameIcon, onOpen, onMenu }: { game: Game; selected: boolean; useCustomArt: boolean; showGameIcon: boolean; onOpen: () => void; onMenu: (x: number, y: number) => void }) {
  const [t, setT] = useState({ x: 0, y: 0, on: false });
  const cover = useGameArt(game.discId, 'cover', Boolean(game.hasCover) && useCustomArt, game.coverVersion);
  const coverAccent = useImageAccent(cover);
  const iconAccent = useImageAccent(game.iconUrl);
  const accent = gameAccent(game, coverAccent, iconAccent);
  const border = cardBorderColor(game, accent);
  const openMenu = (e: ReactMouseEvent) => {
    e.preventDefault();
    e.stopPropagation();
    onMenu(e.clientX, e.clientY);
  };
  return (
    <div className="cardbox" onContextMenu={openMenu}>
    <motion.button
      className="card3d"
      {...rise(0.08)}
      onClick={onOpen}
      onMouseMove={(e) => {
        const r = e.currentTarget.getBoundingClientRect();
        setT({ x: (e.clientX - r.left) / r.width - 0.5, y: (e.clientY - r.top) / r.height - 0.5, on: true });
      }}
      onMouseLeave={() => setT({ x: 0, y: 0, on: false })}
      style={{ transform: `perspective(900px) rotateY(${t.x * 14}deg) rotateX(${t.y * -14}deg) scale(${t.on ? 1.03 : 1})`, background: cardSky(game, accent), borderColor: border }}
    >
      <CardScenery game={game} accent={accent} />
      {cover && (
        <img
          key={`${game.discId}-cover`}
          className="card-pic"
          src={cover}
          alt=""
          draggable={false}
          decoding="async"
          onLoad={(e) => { e.currentTarget.hidden = false; }}
          onError={(e) => { e.currentTarget.hidden = true; }}
        />
      )}
      {showGameIcon && game.iconUrl && /^data:image\/(png|jpeg|webp);base64,/.test(game.iconUrl) && (
        <img
          key={`${game.discId}-icon`}
          className="card-icon"
          src={game.iconUrl}
          alt=""
          draggable={false}
          decoding="async"
          style={{ borderColor: border }}
          onLoad={(e) => { e.currentTarget.hidden = false; }}
          onError={(e) => { e.currentTarget.hidden = true; }}
        />
      )}
      <div className="shine" style={{ background: `radial-gradient(60% 50% at ${(t.x + 0.5) * 100}% ${(t.y + 0.5) * 100}%, rgba(255,240,210,.28), transparent 60%)` }} />
      <div className="meta">
        {game.supported ? (
          !game.notice ? (
            <span className="chip" style={{ alignSelf: 'flex-start' }}><span className="dot" /> {selected ? 'Selected · ready to play' : 'Ready to play'}</span>
          ) : (
            <span className="chip warn" style={{ alignSelf: 'flex-start' }}><AlertIcon size={14} /> {copyLabel(game.verification)}</span>
          )
        ) : (
          <span className="chip warn" style={{ alignSelf: 'flex-start' }}>Not supported yet</span>
        )}
        <b>{gameName(game)}</b>
        <span style={{ color: 'var(--ink-2)', fontSize: 13 }}>{game.region} · {game.discId}</span>
      </div>
    </motion.button>
    <button className="card-more" data-nav-skip aria-label={`Options for ${gameName(game)}`} title="Options" onClick={(e) => { const r = e.currentTarget.getBoundingClientRect(); onMenu(r.left, r.bottom + 6); }}><span aria-hidden="true">⋯</span></button>
    </div>
  );
}

// A card's own menu: a right click on it (a long press on a touch screen, Y on a controller) or its button.
function CardMenu({ game, at, playing, onSettings, onControls, onRemove, onClose }: {
  game: Game; at: { x: number; y: number }; playing: boolean; onSettings: () => void; onControls: () => void; onRemove: () => void; onClose: () => void;
}) {
  const [asking, setAsking] = useState(false);
  const box = useRef<HTMLDivElement>(null);
  const close = useRef(onClose);
  close.current = onClose;
  // Beside the pointer, and always whole inside the window.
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
  // The ISO is used where the player has it, unless the launcher keeps a copy of its own.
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

export function Library({ android, games, selectedDisc, useCustomArt, showGameIcon, playing, onAddCopy, onOpen, onSettings, onControls, onRemove }: { android: boolean; games: Game[]; selectedDisc: string; useCustomArt: boolean; showGameIcon: boolean; playing: boolean; onAddCopy: () => void; onOpen: (game: Game) => void; onSettings: (game: Game) => void; onControls: (game: Game) => void; onRemove: (game: Game) => void }) {
  const [menu, setMenu] = useState<{ game: Game; x: number; y: number } | null>(null);
  return (
    <section style={{ display: 'flex', flexDirection: 'column', gap: 22 }}>
      <motion.div className="page-title" {...rise(0)}>
        <h2>Library</h2>
        <p>Games you have added from your own copies.</p>
      </motion.div>
      <div className="grid">
        {games.map((g) => <GameCard key={g.id + g.discId} game={g} selected={g.discId === selectedDisc} useCustomArt={useCustomArt} showGameIcon={showGameIcon} onOpen={() => onOpen(g)} onMenu={(x, y) => setMenu({ game: g, x, y })} />)}
        <motion.button className="addcard" {...rise(0.16)} onClick={onAddCopy} data-nav-default={games.length === 0 ? '' : undefined}>
          <span className="plus"><PlusIcon /></span>
          <b>{games.length === 0 ? 'Add my copy' : 'Add another copy'}</b>
          <span>{android ? 'Pick your PSP or PS2 ISO.' : 'Pick your PSP or PS2 ISO, or your 3DS cartridge (.cci, .3ds).'} It is checked on this system and never uploaded anywhere.</span>
        </motion.button>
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
