import type { CSSProperties } from 'react';

/**
 * Original Hunter's Guild visual motifs, heraldic emblems, Sharpness Gauge, and brass filigree.
 * 100% original vector geometry inspired by Monster Hunter's classic guild-hall, tribal monster-tile,
 * and expeditionary craft traditions (no copyrighted Capcom artwork or logos).
 */

/** Four forged-brass corner filigree brackets pinned to any panel without stretching. */
export function GuildCorners({ size = 26, subtle = false }: { size?: number; subtle?: boolean }) {
  const corner = (pos: string) => (
    <svg
      key={pos}
      className={`guild-corner guild-corner-${pos}`}
      width={size}
      height={size}
      viewBox="0 0 36 36"
      fill="none"
      aria-hidden="true"
      style={{ opacity: subtle ? 0.52 : 0.9 }}
    >
      <path d="M2 34V8L8 2H34" stroke="var(--brass-light)" strokeWidth="1.8" strokeLinecap="square" />
      <path d="M7 27V11L11 7H27" stroke="var(--brass-base)" strokeWidth="1" strokeOpacity="0.65" />
      <path d="M2 2H14L10 6H6V10L2 14V2Z" fill="var(--brass-base)" fillOpacity="0.28" />
      <rect x="6.5" y="6.5" width="3.4" height="3.4" transform="rotate(45 8.2 8.2)" fill="var(--brass-light)" />
    </svg>
  );
  return (
    <div className="guild-corners" aria-hidden="true">
      {corner('tl')}
      {corner('tr')}
      {corner('bl')}
      {corner('br')}
    </div>
  );
}

/** Tapered hammered-brass hairline divider with centered diamond gem. */
export function GuildDivider({ style }: { style?: CSSProperties }) {
  return (
    <div className="guild-divider" aria-hidden="true" style={style}>
      <span className="guild-divider-gem" />
    </div>
  );
}

/** Iconic Monster Hunter Sword-Blade Sharpness Meter (0..100%) for verification, updates & progress. */
export function SharpnessGauge({
  percent,
  compact = false,
  label,
}: {
  percent: number;
  compact?: boolean;
  label?: string;
}) {
  const clamped = Math.max(0, Math.min(100, percent));
  const fillWidth = Math.round((clamped / 100) * 292);
  const tier =
    clamped >= 98 ? 'Purple'
    : clamped >= 84 ? 'White'
    : clamped >= 68 ? 'Blue'
    : clamped >= 50 ? 'Green'
    : clamped >= 32 ? 'Yellow'
    : clamped >= 16 ? 'Orange'
    : 'Red';

  return (
    <div className={'sharpness-gauge' + (compact ? ' compact' : '')} role="progressbar" aria-valuenow={Math.round(clamped)} aria-valuemin={0} aria-valuemax={100} aria-label={label ?? `Progress ${Math.round(clamped)}%`}>
      <svg viewBox="0 0 364 42" fill="none" aria-hidden="true" className="sharpness-svg">
        <defs>
          <linearGradient id="sg-hilt" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="var(--brass-light)" />
            <stop offset="50%" stopColor="var(--brass-base)" />
            <stop offset="100%" stopColor="var(--brass-dark)" />
          </linearGradient>
          <clipPath id="sg-blade-shape">
            <path d="M62 11H326L354 21L326 31H62V11Z" />
          </clipPath>
          <clipPath id="sg-fill-clip">
            <rect x="62" y="10" width={fillWidth} height="22" />
          </clipPath>
        </defs>
        {/* Pommel & leather grip */}
        <rect x="8" y="16" width="34" height="10" rx="1.5" fill="#231b15" stroke="url(#sg-hilt)" strokeWidth="1.4" />
        <line x1="16" y1="16" x2="14" y2="26" stroke="url(#sg-hilt)" strokeWidth="1" strokeOpacity="0.6" />
        <line x1="24" y1="16" x2="22" y2="26" stroke="url(#sg-hilt)" strokeWidth="1" strokeOpacity="0.6" />
        <line x1="32" y1="16" x2="30" y2="26" stroke="url(#sg-hilt)" strokeWidth="1" strokeOpacity="0.6" />
        <circle cx="9" cy="21" r="4.8" fill="url(#sg-hilt)" />
        {/* Guard */}
        <path d="M44 5H54L59 21L54 37H44L48 21L44 5Z" fill="url(#sg-hilt)" stroke="#261c0f" strokeWidth="1.2" />
        {/* Dark empty blade cavity */}
        <path d="M60 9H328L358 21L328 33H60V9Z" fill="#0d1012" stroke="url(#sg-hilt)" strokeWidth="1.8" />
        {/* Active sharpness tiers clipped to progress */}
        <g clipPath="url(#sg-blade-shape)">
          <g clipPath="url(#sg-fill-clip)">
            <rect x="62"  y="11" width="44" height="20" fill="#d93829" />
            <rect x="106" y="11" width="44" height="20" fill="#e87a24" />
            <rect x="150" y="11" width="48" height="20" fill="#ebd134" />
            <rect x="198" y="11" width="48" height="20" fill="#58c947" />
            <rect x="246" y="11" width="44" height="20" fill="#3888e8" />
            <rect x="290" y="11" width="34" height="20" fill="#eef2f7" />
            <rect x="324" y="11" width="34" height="20" fill="#a55eea" />
            <rect x="62"  y="11" width="294" height="7" fill="#ffffff" fillOpacity="0.24" />
          </g>
        </g>
      </svg>
      {label && (
        <div className="sharpness-meta">
          <span>{label}</span>
          <span>{tier.toUpperCase()} · {Math.round(clamped)}%</span>
        </div>
      )}
    </div>
  );
}

/** Scalloped Hunter's Guild Wax Seal for verified copies, launch stamps, and warnings. */
export function WaxSeal({
  variant = 'verified',
  size = 86,
}: {
  variant?: 'verified' | 'warn' | 'quest';
  size?: number;
}) {
  const palette =
    variant === 'warn'
      ? { hi: '#f2c14e', mid: '#c48622', lo: '#6e450c', stroke: '#4a2c06', glyph: '#ffeab0' }
      : variant === 'quest'
      ? { hi: '#e6c67c', mid: '#b68c3e', lo: '#664a17', stroke: '#3d2a0b', glyph: '#fff3d1' }
      : { hi: '#d9483e', mid: '#9e221c', lo: '#5e110e', stroke: '#3b0907', glyph: '#f7d8b5' };

  return (
    <svg width={size} height={size} viewBox="0 0 120 120" fill="none" aria-hidden="true" className="wax-seal">
      <defs>
        <radialGradient id={`wax-${variant}`} cx="36%" cy="30%" r="68%">
          <stop offset="0%" stopColor={palette.hi} />
          <stop offset="58%" stopColor={palette.mid} />
          <stop offset="100%" stopColor={palette.lo} />
        </radialGradient>
      </defs>
      <path
        d="M60 8C67 8 72 12 78 14C85 16 93 17 98 23C103 29 102 37 106 44C110 51 114 57 112 65C110 73 105 78 103 85C101 92 98 100 91 104C84 108 76 105 69 109C62 113 55 114 48 110C41 106 34 107 27 103C20 99 18 91 14 84C10 77 7 70 9 62C11 54 14 48 15 41C16 33 19 25 26 20C33 15 41 16 48 12C53 9 56 8 60 8Z"
        fill={`url(#wax-${variant})`}
        stroke={palette.stroke}
        strokeWidth="2.2"
      />
      <circle cx="60" cy="60" r="39" stroke={palette.stroke} strokeWidth="2.4" strokeOpacity="0.6" />
      <circle cx="60" cy="60" r="35" stroke={palette.glyph} strokeWidth="1" strokeOpacity="0.35" />
      {variant === 'warn' ? (
        <g stroke={palette.glyph} strokeWidth="5" strokeLinecap="round">
          <line x1="60" y1="38" x2="60" y2="66" />
          <circle cx="60" cy="80" r="2.8" fill={palette.glyph} stroke="none" />
        </g>
      ) : variant === 'quest' ? (
        <path
          d="M60 32L67 51L86 53L71 65L75 84L60 73L45 84L49 65L34 53L53 51L60 32Z"
          fill={palette.glyph}
          fillOpacity="0.9"
          stroke={palette.stroke}
          strokeWidth="1.4"
        />
      ) : (
        <path
          d="M41 61L54 74L80 46"
          stroke={palette.glyph}
          strokeWidth="6.5"
          strokeLinecap="round"
          strokeLinejoin="round"
        />
      )}
    </svg>
  );
}

/** Rotating engraved Hunter's Guild compass ring replacing generic CSS spinners. */
export function GuildCompassSpinner({ size = 104 }: { size?: number }) {
  return (
    <div className="guild-spinner" style={{ width: size, height: size }} aria-hidden="true">
      <svg viewBox="0 0 120 120" fill="none" className="guild-spinner-outer">
        <circle cx="60" cy="60" r="52" stroke="var(--brass-base)" strokeWidth="1.5" strokeOpacity="0.32" />
        <circle cx="60" cy="60" r="45" stroke="var(--brass-light)" strokeWidth="2.4" strokeDasharray="36 18 8 18" strokeLinecap="square" />
        <polygon points="60,4 64,14 56,14" fill="var(--brass-light)" />
        <polygon points="60,116 64,106 56,106" fill="var(--brass-light)" />
        <polygon points="4,60 14,56 14,64" fill="var(--brass-light)" />
        <polygon points="116,60 106,56 106,64" fill="var(--brass-light)" />
      </svg>
      <svg viewBox="0 0 120 120" fill="none" className="guild-spinner-inner">
        <path d="M60 30L66 54L90 60L66 66L60 90L54 66L30 60L54 54L60 30Z" fill="var(--brass-base)" fillOpacity="0.85" />
        <circle cx="60" cy="60" r="6" fill="var(--ground)" stroke="var(--brass-light)" strokeWidth="2" />
      </svg>
    </div>
  );
}

/** Engraved gold or Master-Rank crimson stars. */
export function RankStars({ count = 3, master = false }: { count?: number; master?: boolean }) {
  return (
    <span className="rank-stars" aria-hidden="true">
      {Array.from({ length: count }, (_, i) => (
        <svg key={i} width="12" height="12" viewBox="0 0 24 24" fill="none">
          <polygon
            points="12,2 15,9 22,9.8 16.6,14.5 18.2,21.5 12,17.8 5.8,21.5 7.4,14.5 2,9.8 9,9"
            fill={master ? '#e05347' : 'var(--brass-light)'}
            stroke="rgba(0,0,0,0.45)"
            strokeWidth="1.2"
          />
        </svg>
      ))}
    </span>
  );
}

/**
 * Original Monster-Hunter-inspired tribal square-tile heraldic emblems.
 * Each game gets a distinct geometric guild crest rendered inside a carved tile frame,
 * inspired by the iconic cave-painting / guild icon aesthetic (100% original geometry).
 */
export function HeraldicGameCrest({
  gameId,
  size = 112,
  variant = 'tile',
  className = '',
}: {
  gameId?: string;
  size?: number;
  variant?: 'tile' | 'watermark';
  className?: string;
}) {
  const id = gameId ?? 'guild';
  return (
    <svg
      width={size}
      height={size}
      viewBox="0 0 128 128"
      fill="none"
      aria-hidden="true"
      className={`heraldic-crest ${className}`}
    >
      {/* Carved Guild Tile Backing Plate & Double Bevel Border */}
      {variant === 'tile' && (
        <rect x="6" y="6" width="116" height="116" rx="4" fill="#130f0c" fillOpacity="0.8" />
      )}
      <rect x="6" y="6" width="116" height="116" rx="4" stroke="currentColor" strokeWidth="2.4" strokeOpacity={variant === 'tile' ? 0.78 : 0.55} />
      <rect x="12" y="12" width="104" height="104" rx="2" stroke="currentColor" strokeWidth="1" strokeOpacity="0.34" strokeDasharray="6 4" />
      {/* Corner Rivets */}
      <rect x="9" y="9" width="5" height="5" fill="currentColor" fillOpacity="0.78" />
      <rect x="114" y="9" width="5" height="5" fill="currentColor" fillOpacity="0.78" />
      <rect x="9" y="114" width="5" height="5" fill="currentColor" fillOpacity="0.78" />
      <rect x="114" y="114" width="5" height="5" fill="currentColor" fillOpacity="0.78" />

      {id === 'mhfu' ? (
        /* Freedom Unite — Shadow Razor-Wing Wyvern Crest */
        <g fill="currentColor">
          {/* Twin Swept Scythe Wings */}
          <path d="M22 86L38 42L60 56L44 74L54 88L22 86Z" fillOpacity="0.82" />
          <path d="M106 86L90 42L68 56L84 74L74 88L106 86Z" fillOpacity="0.82" />
          {/* Feline Horned Head Silhouette */}
          <path d="M46 32L56 44H72L82 32L79 54L64 66L49 54L46 32Z" />
          {/* Razor Tail Fan */}
          <path d="M64 72L52 104L64 96L76 104L64 72Z" fillOpacity="0.9" />
          {/* Piercing Crimson Eye Slits */}
          <polygon points="53,48 61,51 55,54" fill="#e84a3c" />
          <polygon points="75,48 67,51 73,54" fill="#e84a3c" />
        </g>
      ) : id === 'mhp3' ? (
        /* Portable 3rd — Thunder Wolf Wyvern Crest */
        <g fill="currentColor">
          {/* Jagged Thunder Mane & Horns */}
          <path d="M32 46L48 26L56 42L64 24L72 42L80 26L96 46L82 56L64 48L46 56L32 46Z" fillOpacity="0.85" />
          {/* Lupine Snout & Jaw */}
          <path d="M42 58L64 48L86 58L78 78L64 88L50 78L42 58Z" />
          {/* Crackling Lightning Arcs */}
          <path d="M24 72L38 66L32 82L46 78L30 100L34 86L22 88L24 72Z" fill="#5eead4" fillOpacity="0.9" />
          <path d="M104 72L90 66L96 82L82 78L98 100L94 86L106 88L104 72Z" fill="#5eead4" fillOpacity="0.9" />
          {/* Glowing Eyes */}
          <polygon points="52,61 60,64 53,67" fill="#13100d" />
          <polygon points="76,61 68,64 75,67" fill="#13100d" />
        </g>
      ) : id === 'mhf2' ? (
        /* Freedom 2 — Glacier Fang Wyvern Crest */
        <g fill="currentColor">
          {/* Striped Broad Forewings */}
          <path d="M20 76L44 40L58 58L36 88L20 76Z" fillOpacity="0.78" />
          <path d="M108 76L84 40L70 58L92 88L108 76Z" fillOpacity="0.78" />
          {/* Heavy Roaring Jaw Crest */}
          <path d="M44 34H84L90 54L74 74H54L38 54L44 34Z" />
          {/* Fang Notches */}
          <polygon points="52,64 57,76 62,64" fill="#13100d" />
          <polygon points="66,64 71,76 76,64" fill="#13100d" />
          {/* Frost Ridge */}
          <path d="M48 92L64 82L80 92L64 104L48 92Z" fill="#7dd3fc" fillOpacity="0.85" />
        </g>
      ) : id === 'mh2' || id === 'mhdos' ? (
        /* Dos — Steel Wind Dragon Crest */
        <g fill="currentColor">
          {/* Swept Metallic Horns */}
          <path d="M36 26L56 44L48 52L26 36L36 26Z" />
          <path d="M92 26L72 44L80 52L102 36L92 26Z" />
          {/* Armored Dragon Head */}
          <path d="M50 44H78L84 64L64 84L44 64L50 44Z" />
          {/* Gale Vortex Ring */}
          <path d="M26 78C34 96 52 104 64 104C76 104 94 96 102 78" stroke="currentColor" strokeWidth="5" fill="none" strokeLinecap="square" />
          <polygon points="54,56 61,59 55,62" fill="#13100d" />
          <polygon points="74,56 67,59 73,62" fill="#13100d" />
        </g>
      ) : id === 'mh3' || id === 'mh3u' || id === 'mh3u_wiiu' ? (
        /* Tri / 3U — Abyssal Sea Leviathan Crest */
        <g fill="currentColor">
          {/* Dorsal Shock Plates */}
          <polygon points="64,22 76,38 52,38" fill="#5eead4" fillOpacity="0.85" />
          <polygon points="40,34 52,48 30,52" fillOpacity="0.8" />
          <polygon points="88,34 76,48 98,52" fillOpacity="0.8" />
          {/* Coiled Sea Serpent Body */}
          <path d="M36 62C36 48 48 42 64 42C80 42 92 48 92 62C92 78 76 82 64 82C50 82 40 88 38 100H90" stroke="currentColor" strokeWidth="9" fill="none" strokeLinecap="square" />
          <circle cx="56" cy="56" r="3.5" fill="#13100d" />
          <circle cx="72" cy="56" r="3.5" fill="#13100d" />
        </g>
      ) : id === 'mh4u' ? (
        /* 4 Ultimate — Eclipse Winged Dragon Crest */
        <g fill="currentColor">
          {/* Eclipse Crescent Halo (cleanly nested inside tile border) */}
          <path d="M46 31A21 21 0 1 1 82 31A16 16 0 1 0 46 31Z" fill="#f2c14e" fillOpacity="0.92" />
          {/* Shrouded Six-Limbed Wing Mantle */}
          <path d="M22 50L56 60L44 98L24 85L22 50Z" fillOpacity="0.86" />
          <path d="M106 50L72 60L84 98L104 85L106 50Z" fillOpacity="0.86" />
          <path d="M64 41L78 64L64 98L50 64L64 41Z" />
          <polygon points="56,62 64,67 72,62 64,72" fill="#f2c14e" />
        </g>
      ) : id === 'mhgu' ? (
        /* Generations Ultimate — Crimson Comet Dragon Crest */
        <g fill="currentColor">
          {/* Swept Forward-Raked Jet Wings */}
          <path d="M18 36L56 56L48 76L24 68L18 36Z" fill="#f05a68" fillOpacity="0.9" />
          <path d="M110 36L72 56L80 76L104 68L110 36Z" fill="#f05a68" fillOpacity="0.9" />
          <path d="M64 26L78 58L64 102L50 58L64 26Z" />
          <polygon points="64,46 70,58 64,70 58,58" fill="#13100d" />
        </g>
      ) : id === 'mh1' || id === 'mhg' || id === 'mhf1' ? (
        /* MH1 / MHG / Freedom — Crowned Flame Wyvern Crest */
        <g fill="currentColor">
          <path d="M20 50L52 44L44 78L24 72L20 50Z" fillOpacity="0.82" />
          <path d="M108 50L76 44L84 78L104 72L108 50Z" fillOpacity="0.82" />
          {/* Crowned Wyvern Head */}
          <path d="M46 28L56 38L64 24L72 38L82 28L78 58L64 74L50 58L46 28Z" />
          {/* Spiked Wyvern Tail */}
          <path d="M64 78L52 102L64 95L76 102L64 78Z" fillOpacity="0.9" />
          <polygon points="55,48 61,51 56,54" fill="#e85838" />
          <polygon points="73,48 67,51 72,54" fill="#e85838" />
        </g>
      ) : (
        /* Default / Welcome — Hunter's Guild Crossed-Blades & Compass Crest */
        <g fill="currentColor">
          <path d="M28 96L90 34L98 26L94 38L36 100L28 96Z" fillOpacity="0.85" />
          <path d="M100 96L38 34L30 26L34 38L92 100L100 96Z" fillOpacity="0.85" />
          <path d="M64 24L92 38V68C92 86 79 99 64 106C49 99 36 86 36 68V38L64 24Z" fill="#15120e" stroke="currentColor" strokeWidth="3.2" />
          <path d="M64 42L70 58L86 64L70 70L64 86L58 70L42 64L58 58L64 42Z" />
          <circle cx="64" cy="64" r="4" fill="#15120e" />
        </g>
      )}
    </svg>
  );
}
