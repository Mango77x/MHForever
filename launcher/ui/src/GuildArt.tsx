import type { CSSProperties } from 'react';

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
