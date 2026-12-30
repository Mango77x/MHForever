// Hunter's Guild faceted stroke icons crafted specifically for the MHForever launcher.

type P = { size?: number; color?: string; width?: number };

const base = (size: number, color: string, width: number) => ({
  width: size,
  height: size,
  viewBox: '0 0 24 24',
  fill: 'none',
  stroke: color,
  strokeWidth: width,
  strokeLinecap: 'square' as const,
  strokeLinejoin: 'miter' as const,
  'aria-hidden': true,
});

/** Quest Board (Home) */
export const HomeIcon = ({ size = 20, color = 'currentColor', width = 1.85 }: P) => (
  <svg {...base(size, color, width)}>
    <rect x="4" y="4" width="16" height="16" rx="1" />
    <path d="M8 9h8M8 13h5" />
    <path d="M12 2v3" />
    <circle cx="15.5" cy="15.5" r="1.5" fill={color} stroke="none" />
  </svg>
);

/** Armory / Library Shelf */
export const LibraryIcon = ({ size = 20, color = 'currentColor', width = 1.85 }: P) => (
  <svg {...base(size, color, width)}>
    <rect x="3" y="3" width="7" height="8" />
    <rect x="14" y="3" width="7" height="8" />
    <rect x="3" y="14" width="7" height="7" />
    <rect x="14" y="14" width="7" height="7" />
  </svg>
);

/** Hunter's Notes (Wiki) */
export const BookIcon = ({ size = 20, color = 'currentColor', width = 1.85 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M5 3h14v18H5z" />
    <path d="M9 3v18M12 8h4M12 12h4" />
  </svg>
);

/** Gathering Hall (Friends) */
export const FriendsIcon = ({ size = 20, color = 'currentColor', width = 1.85 }: P) => (
  <svg {...base(size, color, width)}>
    <circle cx="9" cy="8" r="3.2" />
    <path d="M3 20c.8-3.4 3.1-5.2 6-5.2s5.2 1.8 6 5.2" />
    <circle cx="16.8" cy="7.5" r="2.4" />
    <path d="M17.5 14.8c1.9.6 3.1 2.2 3.5 5.2" />
  </svg>
);

/** Smithy / Workshop (Settings) */
export const SlidersIcon = ({ size = 20, color = 'currentColor', width = 1.85 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M3 7h10M18 7h3M3 17h4M12 17h9" />
    <rect x="13" y="4.8" width="4.4" height="4.4" transform="rotate(45 15.2 7)" />
    <rect x="7.5" y="14.8" width="4.4" height="4.4" transform="rotate(45 9.7 17)" />
  </svg>
);

/** Depart / Play Blade */
export const PlayIcon = ({ size = 20, color = 'currentColor' }: P) => (
  <svg width={size} height={size} viewBox="0 0 24 24" fill={color} aria-hidden="true">
    <path d="M6 3.5L20.5 12L6 20.5L9.2 12L6 3.5Z" />
  </svg>
);

export const CheckIcon = ({ size = 14, color = 'currentColor', width = 2.8 }: P) => (
  <svg {...base(size, color, width)}><path d="M4.5 12.5l5 5L19.5 6.5" /></svg>
);

export const CopyIcon = ({ size = 15, color = 'currentColor', width = 1.8 }: P) => (
  <svg {...base(size, color, width)}>
    <rect x="9" y="9" width="11" height="11" />
    <path d="M5 15V5h10" />
  </svg>
);

export const ChevronIcon = ({ size = 15, color = 'currentColor', width = 2.2 }: P) => (
  <svg {...base(size, color, width)}><path d="M6 9l6 6 6-6" /></svg>
);

export const PlusIcon = ({ size = 24, color = 'currentColor', width = 2.2 }: P) => (
  <svg {...base(size, color, width)}><path d="M12 5v14M5 12h14" /></svg>
);

export const CloseIcon = ({ size = 19, color = 'currentColor', width = 2.1 }: P) => (
  <svg {...base(size, color, width)}><path d="M6 6l12 12M18 6 6 18" /></svg>
);

export const AlertIcon = ({ size = 17, color = 'currentColor', width = 2.1 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M12 3 2.5 20h19L12 3Z" />
    <path d="M12 9.5v4.5M12 17.5v.01" />
  </svg>
);

export const FolderIcon = ({ size = 17, color = 'currentColor', width = 1.9 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M3 6h6l2 2h10v11H3V6Z" />
  </svg>
);

export const SoundOnIcon = ({ size = 16, color = 'currentColor', width = 1.8 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M4 9.5h4l5-4v13l-5-4H4v-5Z" />
    <path d="M16.5 8.5c1.5 1.5 1.5 5.5 0 7" />
    <path d="M19.5 6c2.5 2.8 2.5 9.2 0 12" />
  </svg>
);

export const SoundOffIcon = ({ size = 16, color = 'currentColor', width = 1.8 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M4 9.5h4l5-4v13l-5-4H4v-5Z" />
    <path d="M16 9l5 6M21 9l-5 6" />
  </svg>
);

export const PaletteIcon = ({ size = 16, color = 'currentColor', width = 1.8 }: P) => (
  <svg {...base(size, color, width)}>
    <path d="M12 3L21 12L12 21L3 12L12 3Z" />
    <circle cx="12" cy="12" r="2.2" fill={color} stroke="none" />
  </svg>
);
