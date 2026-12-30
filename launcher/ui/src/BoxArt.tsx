import type { Game } from './bridge';
import { useGameArt } from './gameArtCache';
import { coverFor } from './guildAssets';

export function BoxArt({game, custom}: {game:Game; custom:boolean}) {
  const art = useGameArt(game.discId, 'cover', Boolean(game.hasCover && custom), game.coverVersion);
  const src = art || coverFor(game.id);
  return <img className="boxFront" draggable={false} alt="" src={src}/>;
}

// Paired wyverns cut from one symmetrical block.
export function GuildMark() {
  return <svg viewBox="0 0 100 96" className="guildMark" aria-hidden="true" fill="currentColor">
    {[1,-1].map(d=><g key={d} transform={d===1?'':'translate(100 0) scale(-1 1)'}>
      <path d="M48 85 14 54l4-10L3 24l27 8 9 13-13-6 7 15-9-4 24 24zM46 65 31 20 8 14 0 0l33 10-3-9 16 16-6 1 7 20z"/>
      <path d="M44 92 10 72l-6-16 17 13-2 3zM5 39l7 9-5 5-5-10z"/>
    </g>)}
    <path d="M50 29 57 49 50 70 43 49zM50 6l5 8-5 8-5-8zM50 80l6 7-6 9-6-9z"/>
  </svg>;
}
