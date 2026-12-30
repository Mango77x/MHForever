import { useSyncExternalStore } from 'react';

export type GuildThemeId = 'classic-guild' | 'forbidden-lands' | 'kamura-ink' | 'new-world';

export interface GuildThemeMeta {
  id: GuildThemeId;
  name: string;
  era: string;
  swatches: [string, string, string];
}

export const GUILD_THEMES: GuildThemeMeta[] = [
  {
    id: 'classic-guild',
    name: 'Classic Guild',
    era: 'Gen 1–2 · Pokke & Kokoto',
    swatches: ['#1d140d', '#1d2d23', '#d9aa43'],
  },
  {
    id: 'forbidden-lands',
    name: 'Wilds Journal',
    era: 'Gen 6 · Naturalist Field Book',
    swatches: ['#e8d8b5', '#5c7d65', '#8f3530'],
  },
  {
    id: 'kamura-ink',
    name: 'Portable 3rd',
    era: 'Gen 3 · Yukumo Indigo',
    swatches: ['#1c2c44', '#f2e7cf', '#9c2d27'],
  },
  {
    id: 'new-world',
    name: 'New World',
    era: 'Gen 5 · Astera & Seliana',
    swatches: ['#12171b', '#c9a45c', '#6be08a'],
  },
];

const STORAGE_KEY = 'mhf-ui-theme';
const VALID = new Set<string>(GUILD_THEMES.map((t) => t.id));
const listeners = new Set<() => void>();

function readTheme(): GuildThemeId {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (raw && VALID.has(raw)) return raw as GuildThemeId;
  } catch { /* SSR or restricted storage */ }
  return 'classic-guild';
}

let currentTheme: GuildThemeId = readTheme();

function applyThemeToDom(id: GuildThemeId) {
  if (typeof document !== 'undefined') {
    document.documentElement.setAttribute('data-mh-theme', id);
  }
}

applyThemeToDom(currentTheme);

export function getGuildTheme(): GuildThemeId {
  return currentTheme;
}

export function setGuildTheme(id: GuildThemeId) {
  if (!VALID.has(id) || id === currentTheme) return;
  currentTheme = id;
  applyThemeToDom(id);
  try {
    localStorage.setItem(STORAGE_KEY, id);
  } catch { /* ignore */ }
  listeners.forEach((l) => l());
}

export function cycleGuildTheme(): GuildThemeId {
  const idx = GUILD_THEMES.findIndex((t) => t.id === currentTheme);
  const next = GUILD_THEMES[(idx + 1) % GUILD_THEMES.length].id;
  setGuildTheme(next);
  return next;
}

const subscribe = (listener: () => void) => {
  listeners.add(listener);
  return () => { listeners.delete(listener); };
};

export function useGuildTheme(): GuildThemeId {
  return useSyncExternalStore(subscribe, getGuildTheme, () => 'classic-guild');
}
