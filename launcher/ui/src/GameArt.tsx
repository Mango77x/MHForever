import { useEffect, useState, type CSSProperties } from 'react';
import type { Game } from './bridge';

// The launcher ships no art from the series (docs/07-launcher-ux.md §1): every scene below is original,
// abstract scenery in the launcher's flat, layered style with the sun/moon in the same position. Each entry
// gets its own distinct landscape: Monster Hunter keeps the launcher's original mountain range in Rathalos
// crimson-and-copper dusk, Monster Hunter G a smoldering Old Volcano caldera and lava fissure, Monster Hunter 2
// (Dos) the ancient Tower in wind-mist, Freedom a royal-blue night coast, Freedom 2 bright glacier peaks,
// Freedom Unite a Great Forest waterfall gorge, Portable 3rd Misty Peaks karst spires with a torii gate and
// arched bridge over a mountain stream, Tri icon-tinted Sandy Plains dunes, 3 Ultimate (3DS) an over/under
// waterline reef, 3 Ultimate (Wii U) a Port Tanzia coastal bay, 4 Ultimate Heaven's Mount floating spires and
// Sanctuary ruins over a sun-kissed sea of clouds, and Generations Ultimate the Ruined Pinnacle under a crimson
// twilight comet.

type Parallax = (depth: number, scale: number) => CSSProperties;

type Palette = { sky: string; far: string; mid: string; near: string; sun: string; border: string };

const MH1_HERO_SKY = 'linear-gradient(180deg, #190b0a 0%, #6b2b1c 28%, #bf6234 58%, #edc384 100%)';
const MH1_CARD_SKY = 'linear-gradient(180deg, #1b0c0b 0%, #7d3522 44%, #ebc182 100%)';
const MH1_HERO: Palette = {
  sky: MH1_HERO_SKY, far: '#5e2318', mid: '#3b150e', near: '#160806', sun: '#ffe08a', border: 'rgba(226, 126, 74, 0.74)',
};
const MH1_CARD: Palette = { ...MH1_HERO, sky: MH1_CARD_SKY };

const MHG_HERO_SKY = 'linear-gradient(180deg, #0c121b 0%, #1e3142 30%, #4d6e7d 62%, #b8cfd4 100%)';
const MHG_CARD_SKY = 'linear-gradient(180deg, #0d141e 0%, #24394a 44%, #b8cfd4 100%)';
const MHG_BORDER = 'rgba(134, 178, 188, 0.72)';

const MH2_HERO_SKY = 'linear-gradient(180deg, #181a12 0%, #464833 28%, #968964 58%, #eee3c2 100%)';
const MH2_CARD_SKY = 'linear-gradient(180deg, #191c13 0%, #505139 44%, #eee3c2 100%)';
const MH2_BORDER = 'rgba(212, 194, 142, 0.74)';

const FREEDOM_SKY = 'linear-gradient(180deg, #050d22 0%, #0d275c 32%, #245cb5 64%, #7db2f2 100%)';
const MHF2_HERO_SKY = 'linear-gradient(180deg, #164468 0%, #2d7cb0 24%, #6ac2eb 58%, #d6f1ff 100%)';
const MHF2_CARD_SKY = 'linear-gradient(180deg, #1a5078 0%, #4da9da 48%, #d8f2ff 100%)';
const MHF2_BORDER = 'rgba(122, 206, 245, 0.72)';
const MHFU_HERO_SKY = 'linear-gradient(180deg, #071911 0%, #174d2f 26%, #58ab6b 58%, #d4f2a6 100%)';
const MHFU_CARD_SKY = 'linear-gradient(180deg, #081c13 0%, #2b7546 44%, #d4f2a6 100%)';

const MHFU_HERO: Palette = {
  sky: MHFU_HERO_SKY, far: '#27693f', mid: '#174529', near: '#091f12', sun: '#ffe08a', border: 'rgba(116, 186, 130, 0.65)',
};
const MHFU_CARD: Palette = { ...MHFU_HERO, sky: MHFU_CARD_SKY };

const MH3_FALLBACK_ACCENT = 'rgb(208, 154, 82)';

const MH3U_HERO_SKY = 'linear-gradient(180deg, #0c4054 0%, #299bb0 30%, #b0f7ef 52%, #0d5063 100%)';
const MH3U_CARD_SKY = 'linear-gradient(180deg, #0c4054 0%, #2a9eb2 28%, #b0f7ef 46%, #0d5063 100%)';
const MH3U_BORDER = 'rgba(104, 232, 220, 0.78)';

const MH3U_WIIU_FALLBACK_ACCENT = 'rgb(123, 162, 111)';

const MH4U_HERO_SKY = 'linear-gradient(180deg, #0b1c22 0%, #1e5059 26%, #59989c 56%, #d9ebe3 100%)';
const MH4U_CARD_SKY = 'linear-gradient(180deg, #0c1f26 0%, #266069 44%, #d9ebe3 100%)';
const MH4U_BORDER = 'rgba(128, 198, 196, 0.74)';

const MHGU_HERO_SKY = 'linear-gradient(180deg, #13091a 0%, #3a1432 28%, #9c2b48 58%, #f59c7d 100%)';
const MHGU_CARD_SKY = 'linear-gradient(180deg, #140a1c 0%, #521a3d 44%, #f29678 100%)';
const MHGU_BORDER = 'rgba(232, 108, 128, 0.76)';

function isMh1(game?: Game): boolean {
  return game?.id === 'mh1';
}

function isMhg(game?: Game): boolean {
  return game?.id === 'mhg';
}

function isMh2(game?: Game): boolean {
  return game?.id === 'mh2';
}

function isFreedom(game?: Game): boolean {
  return game?.id === 'mhf1';
}

function isFreedom2(game?: Game): boolean {
  return game?.id === 'mhf2';
}

function isFreedomUnite(game?: Game): boolean {
  return game?.id === 'mhfu';
}

function isPortable3rd(game?: Game): boolean {
  return game?.id === 'mhp3';
}

function isMh3(game?: Game): boolean {
  return game?.id === 'mh3';
}

function isMh3u(game?: Game): boolean {
  return game?.id === 'mh3u';
}

function isMh3uWiiU(game?: Game): boolean {
  return game?.id === 'mh3u_wiiu' || game?.id === 'mh3u-wiiu' || game?.id === 'mh3g_hd';
}

function isMh4u(game?: Game): boolean {
  return game?.id === 'mh4u';
}

function isMhgu(game?: Game): boolean {
  return game?.id === 'mhgu';
}

function rgbOf(accent?: string): [number, number, number] | undefined {
  if (!accent) return undefined;
  const m = accent.match(/rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)/i);
  return m ? [Number(m[1]), Number(m[2]), Number(m[3])] : undefined;
}

function rgbToHsl(r: number, g: number, b: number): [number, number, number] {
  r /= 255; g /= 255; b /= 255;
  const max = Math.max(r, g, b), min = Math.min(r, g, b);
  const l = (max + min) / 2;
  if (max === min) return [0, 0, l];
  const d = max - min;
  const s = l > 0.5 ? d / (2 - max - min) : d / (max + min);
  let h = 0;
  if (max === r) h = (g - b) / d + (g < b ? 6 : 0);
  else if (max === g) h = (b - r) / d + 2;
  else h = (r - g) / d + 4;
  return [h * 60, s, l];
}

function hsl(h: number, s: number, l: number, a = 1): string {
  const hue = ((Math.round(h) % 360) + 360) % 360;
  return `hsla(${hue}, ${Math.round(s)}%, ${Math.round(l)}%, ${a})`;
}

function accentBorder(accent?: string): string {
  const rgb = rgbOf(accent);
  if (!rgb) return MHFU_HERO.border;
  const [h, s] = rgbToHsl(...rgb);
  if (s < 0.08) return 'rgba(168, 178, 192, 0.6)';
  return hsl(h, Math.max(35, Math.min(75, s * 100)), 65, 0.6);
}

function paletteFromAccent(accent: string | undefined, kind: 'hero' | 'card'): Palette {
  const rgb = rgbOf(accent);
  const [rawH, rawS] = rgb ? rgbToHsl(...rgb) : [135, 0.35];
  const neutral = Boolean(rgb) && rawS < 0.08;
  const h = neutral ? 215 : rawH;
  const s = neutral ? 0.12 : Math.max(0.3, Math.min(0.7, rawS));
  const sky = kind === 'hero'
    ? `linear-gradient(180deg, ${hsl(h, s * 55, 8)} 0%, ${hsl(h, s * 60, 18)} 45%, ${hsl(h, s * 65, 58)} 100%)`
    : `linear-gradient(180deg, ${hsl(h, s * 55, 8)}, ${hsl(h, s * 60, 28)} 60%, ${hsl(h, s * 65, 62)})`;
  return {
    sky,
    far: hsl(h, s * 55, 36),
    mid: hsl(h, s * 60, 22),
    near: hsl(h, s * 65, 10),
    sun: neutral ? 'hsla(215, 22%, 86%, 1)' : hsl((h + 35) % 360, 60, 82),
    border: accentBorder(accent),
  };
}

type DesertPalette = Palette & { midLit: string };

// Warm, icon-tinted desert palette for Monster Hunter Tri (Sandy Plains / Great Desert):
// follows the icon's hue while keeping rich sunlit/shaded dune contrast and a warm golden sun.
function desertPalette(accent: string | undefined, kind: 'hero' | 'card'): DesertPalette {
  const rgb = rgbOf(accent ?? MH3_FALLBACK_ACCENT);
  const [h, rawS] = rgb ? rgbToHsl(...rgb) : [36, 0.45];
  const s = Math.max(0.45, Math.min(0.75, rawS * 1.45));
  const sky = kind === 'hero'
    ? `linear-gradient(180deg, ${hsl(h - 10, s * 82, 10)} 0%, ${hsl(h - 6, s * 92, 27)} 30%, ${hsl(h, s * 98, 56)} 62%, ${hsl(h + 6, s * 100, 82)} 100%)`
    : `linear-gradient(180deg, ${hsl(h - 10, s * 82, 11)} 0%, ${hsl(h - 4, s * 94, 34)} 48%, ${hsl(h + 6, s * 100, 80)} 100%)`;
  return {
    sky,
    far: hsl(h - 4, s * 86, 46),
    midLit: hsl(h - 1, s * 94, 34),
    mid: hsl(h - 8, s * 90, 21),
    near: hsl(h - 10, s * 85, 10),
    sun: hsl(h + 7, 88, 83),
    border: hsl(h + 2, Math.max(48, Math.min(78, s * 115)), 66, 0.72),
  };
}

type TanziaPalette = Palette & { seaTop: string; seaMid: string; seaBot: string };

// Coastal seafoam-verdigris harbor palette for Monster Hunter 3 Ultimate (Wii U — Port Tanzia):
// follows the Wii U icon's mint-jade hue while shifting smoothly toward deep maritime harbor waters.
function tanziaPalette(accent: string | undefined, kind: 'hero' | 'card'): TanziaPalette {
  const rgb = rgbOf(accent ?? MH3U_WIIU_FALLBACK_ACCENT);
  const [h, rawS] = rgb ? rgbToHsl(...rgb) : [106, 0.22];
  const s = Math.max(0.42, Math.min(0.65, rawS * 2.1));
  const sky = kind === 'hero'
    ? `linear-gradient(180deg, ${hsl(h + 60, s * 95, 8)} 0%, ${hsl(h + 56, s * 98, 22)} 30%, ${hsl(h + 50, s * 98, 52)} 62%, ${hsl(h + 36, s * 100, 88)} 100%)`
    : `linear-gradient(180deg, ${hsl(h + 60, s * 95, 9)} 0%, ${hsl(h + 54, s * 98, 30)} 46%, ${hsl(h + 36, s * 100, 88)} 100%)`;
  return {
    sky,
    far: hsl(h + 54, s * 82, 34),
    mid: hsl(h + 60, s * 86, 18),
    near: hsl(h + 64, s * 85, 7),
    seaTop: hsl(h + 66, s * 95, 28),
    seaMid: hsl(h + 70, s * 90, 16),
    seaBot: hsl(h + 74, s * 85, 8),
    sun: '#ffe696',
    border: hsl(h + 38, 60, 68, 0.74),
  };
}

// A game's own accent: the uploaded picture when there is one, otherwise the icon of a game we have no tuned palette for.
export function gameAccent(game: Game | undefined, imageAccent?: string, iconAccent?: string): string | undefined {
  if (imageAccent) return imageAccent;
  if (!game || isMh1(game) || isMhg(game) || isMh2(game) || isFreedom(game) || isFreedom2(game) || isFreedomUnite(game) || isMh3u(game) || isMh4u(game) || isMhgu(game)) return undefined;
  return iconAccent;
}

const accentCache = new Map<string, string>();

// The average of the vivid pixels of an icon or uploaded picture, for the fallback palette and the card edge.
export function useImageAccent(src?: string | null): string | undefined {
  const [accent, setAccent] = useState<string | undefined>(() => (src ? accentCache.get(src) : undefined));
  useEffect(() => {
    if (!src) {
      setAccent(undefined);
      return;
    }
    const cached = accentCache.get(src);
    if (cached) {
      setAccent(cached);
      return;
    }
    let cancelled = false;
    const img = new Image();
    img.decoding = 'async';
    img.onload = () => {
      if (cancelled) return;
      try {
        const size = 32;
        const canvas = document.createElement('canvas');
        canvas.width = size;
        canvas.height = size;
        const ctx = canvas.getContext('2d', { willReadFrequently: true });
        if (!ctx) return;
        ctx.drawImage(img, 0, 0, size, size);
        const data = ctx.getImageData(0, 0, size, size).data;
        let r = 0, g = 0, b = 0, n = 0;
        for (let i = 0; i < data.length; i += 4) {
          if (data[i + 3] < 128) continue;
          const rr = data[i], gg = data[i + 1], bb = data[i + 2];
          const max = Math.max(rr, gg, bb), min = Math.min(rr, gg, bb);
          if (max < 24 || min > 240) continue; // ignore black borders and white paper
          const weight = 1 + ((max - min) / (max || 1)) * 3; // a vivid logo wins over a dull background
          r += rr * weight;
          g += gg * weight;
          b += bb * weight;
          n += weight;
        }
        if (n === 0) return;
        const color = `rgb(${Math.round(r / n)}, ${Math.round(g / n)}, ${Math.round(b / n)})`;
        accentCache.set(src, color);
        setAccent(color);
      } catch {
        // A picture the browser cannot read keeps the drawn palette.
      }
    };
    img.onerror = () => {
      if (!cancelled) setAccent(undefined);
    };
    img.src = src;
    return () => { cancelled = true; };
  }, [src]);
  return accent;
}

export function heroSky(game?: Game, accent?: string): string {
  if (isMh1(game)) return MH1_HERO_SKY;
  if (isMhg(game)) return MHG_HERO_SKY;
  if (isMh2(game)) return MH2_HERO_SKY;
  if (isFreedom(game)) return FREEDOM_SKY;
  if (isFreedom2(game)) return MHF2_HERO_SKY;
  if (isFreedomUnite(game)) return MHFU_HERO_SKY;
  if (isMh3(game)) return desertPalette(accent, 'hero').sky;
  if (isMh3u(game)) return MH3U_HERO_SKY;
  if (isMh3uWiiU(game)) return tanziaPalette(accent, 'hero').sky;
  if (isMh4u(game)) return MH4U_HERO_SKY;
  if (isMhgu(game)) return MHGU_HERO_SKY;
  return paletteFromAccent(accent, 'hero').sky;
}

export function cardSky(game: Game, accent?: string): string {
  if (isMh1(game)) return MH1_CARD_SKY;
  if (isMhg(game)) return MHG_CARD_SKY;
  if (isMh2(game)) return MH2_CARD_SKY;
  if (isFreedom(game)) return FREEDOM_SKY;
  if (isFreedom2(game)) return MHF2_CARD_SKY;
  if (isFreedomUnite(game)) return MHFU_CARD_SKY;
  if (isMh3(game)) return desertPalette(accent, 'card').sky;
  if (isMh3u(game)) return MH3U_CARD_SKY;
  if (isMh3uWiiU(game)) return tanziaPalette(accent, 'card').sky;
  if (isMh4u(game)) return MH4U_CARD_SKY;
  if (isMhgu(game)) return MHGU_CARD_SKY;
  return paletteFromAccent(accent, 'card').sky;
}

export function cardBorderColor(game: Game, accent?: string): string {
  if (isMh3(game)) return desertPalette(accent, 'card').border;
  if (isMh3uWiiU(game)) return tanziaPalette(accent, 'card').border;
  if (accent) return accentBorder(accent);
  if (isMh1(game)) return MH1_HERO.border;
  if (isMhg(game)) return MHG_BORDER;
  if (isMh2(game)) return MH2_BORDER;
  if (isFreedom(game)) return 'rgba(88, 148, 232, 0.68)';
  if (isFreedom2(game)) return MHF2_BORDER;
  if (isFreedomUnite(game)) return MHFU_HERO.border;
  if (isMh3u(game)) return MH3U_BORDER;
  if (isMh4u(game)) return MH4U_BORDER;
  if (isMhgu(game)) return MHGU_BORDER;
  return accentBorder(undefined);
}

/** The wide banner's edge follows its picture, or its own drawn palette when there is none. */
export function heroBorderColor(game: Game | undefined, accent?: string): string | undefined {
  return game ? cardBorderColor(game, accent) : undefined;
}

/** The wide scene behind the game's name on Home. */
export function HeroScenery({ game, layer, accent }: { game?: Game; layer: Parallax; accent?: string }) {
  if (isMhg(game)) {
    return (
      <>
        {/* Far: Old Volcano / Battleground cone with a subtle cool ash plume and crisp lava overflowing from the crater. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhg-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#ffbe7a" stopOpacity=".36" />
              <stop offset="55%" stopColor="#ffbe7a" stopOpacity=".1" />
              <stop offset="100%" stopColor="#ffbe7a" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mhg-hero-smoke" x1="0" y1="1" x2="0.4" y2="0">
              <stop offset="0%" stopColor="#d2e4e6" stopOpacity=".32" />
              <stop offset="55%" stopColor="#9ab7c0" stopOpacity=".14" />
              <stop offset="100%" stopColor="#9ab7c0" stopOpacity="0" />
            </linearGradient>
            <linearGradient id="mhg-hero-flow" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#ffe28a" />
              <stop offset="32%" stopColor="#ff8c30" />
              <stop offset="100%" stopColor="#e6531c" />
            </linearGradient>
            <filter id="mhg-hero-smoke-blur" filterUnits="userSpaceOnUse" x="460" y="20" width="380" height="220">
              <feGaussianBlur stdDeviation="12" />
            </filter>
          </defs>
          <circle cx="880" cy="166" r="165" fill="url(#mhg-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill="#ffad5c" opacity=".92" />
          {/* Delicate, harmonious cool volcanic smoke drifting gently up-right from inside the caldera. */}
          <path
            filter="url(#mhg-hero-smoke-blur)"
            d="M534 198 C532 154 574 118 648 92 C700 74 748 76 782 90 C738 108 696 130 662 158 C640 176 626 190 618 198 Z"
            fill="url(#mhg-hero-smoke)"
          />
          {/* Monumental asymmetric volcano cone with sweeping concave slopes and a crisp broken caldera rim. */}
          <path
            d="M0 316 L112 292 L226 300 L358 268 C432 246 482 214 518 178 L556 195 L594 195 L630 184 C676 220 738 262 818 288 C888 308 962 292 1046 256 L1128 270 L1200 254 L1200 500 L0 500 Z"
            fill="#2b3f4f"
          />
          {/* Crisp flat-vector sunlit right flank catching subtle warm light from the amber sun. */}
          <path
            d="M630 184 C676 220 738 262 818 288 L764 286 C704 254 658 220 622 194 Z"
            fill="#ffbe7a"
            opacity=".14"
          />
          {/* Razor-clean flat-vector lava cascade overflowing directly from the crater lip down into the gorge. */}
          <path
            d="M556 195 L594 195 L588 206 L592 230 L578 266 L604 316 L614 374 L562 374 L574 318 L554 268 L568 230 L562 206 Z"
            fill="url(#mhg-hero-flow)"
          />
          <path
            d="M566 195 L584 195 L581 206 L584 230 L570 266 L592 316 L598 374 L576 374 L582 318 L562 268 L573 230 L569 206 Z"
            fill="#ffe69c"
            opacity=".62"
          />
        </svg>
        {/* Middle: solid basalt canyon cliffs parting at the volcano's base to channel the pouring lava forward. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mhg-hero-magma" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#ffcb6b" />
              <stop offset="28%" stopColor="#ff7c29" />
              <stop offset="70%" stopColor="#c93816" />
              <stop offset="100%" stopColor="#59160c" />
            </linearGradient>
          </defs>
          <rect x="360" y="354" width="480" height="146" fill="url(#mhg-hero-magma)" />
          {/* Solid left & right basalt canyon walls hugging the lava mouth at x=548..626 and widening forward. */}
          <path
            d="M0 318 L128 298 L244 326 L362 308 L468 338 L548 354 L516 376 L456 392 L412 426 L372 500 L0 500 Z"
            fill="#182735"
          />
          <path
            d="M626 354 L726 336 L854 312 L994 294 L1112 312 L1200 296 L1200 500 L824 500 L778 424 L724 390 L664 374 Z"
            fill="#182735"
          />
          {/* Subtle cooled-basalt rock shelf dividing the widening lava stream cleanly inside the gorge. */}
          <path d="M512 414 L568 400 L642 402 L688 416 L666 426 L526 426 Z" fill="#101b26" />
        </svg>
        {/* Near: deep obsidian-slate volcanic foreground rim keeping the title and buttons sharp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 400 L142 390 L268 416 L416 428 L586 446 L754 432 L914 402 L1066 388 L1200 400 L1200 500 L0 500 Z"
            fill="#090f16"
          />
        </svg>
      </>
    );
  }

  if (isMh2(game)) {
    return (
      <>
        {/* Far: Monster Hunter 2 (Dos) ancient ruined Tower rising through Kushala wind-mist under a pale silver-champagne sun. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mh2-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#f5eed2" stopOpacity=".4" />
              <stop offset="55%" stopColor="#e4dec8" stopOpacity=".12" />
              <stop offset="100%" stopColor="#e4dec8" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mh2-hero-mist" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#ebe5d1" stopOpacity=".44" />
              <stop offset="56%" stopColor="#a39f8c" stopOpacity=".16" />
              <stop offset="100%" stopColor="#3b3d32" stopOpacity="0" />
            </linearGradient>
            <filter id="mh2-hero-mist-blur" x="-5%" y="-25%" width="110%" height="150%">
              <feGaussianBlur stdDeviation="9" />
            </filter>
          </defs>
          <circle cx="880" cy="166" r="165" fill="url(#mh2-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill="#f5eed2" opacity=".94" />
          {/* Distant highland ridges and the monumental tapering ancient Tower framed between the title and the sun. */}
          <path
            d="M0 308 L108 282 L214 296 L336 272 L456 302 L512 294 L524 252 L538 250 L546 196 L556 194 L562 142 L582 140 L588 150 L608 148 L614 136 L632 138 L638 194 L648 196 L656 250 L670 252 L682 298 L776 312 L904 304 L1022 254 L1098 238 L1152 252 L1200 244 L1200 500 L0 500 Z"
            fill="#5e5b46"
            opacity=".94"
          />
          {/* Subtle champagne sun-rim catching the sun-facing eastern tiers of the ancient Tower. */}
          <path d="M632 138 L638 194 L626 194 L622 140 Z" fill="#f5eed2" opacity=".24" />
          <path d="M648 196 L656 250 L642 250 L636 196 Z" fill="#f5eed2" opacity=".2" />
          <path d="M670 252 L682 298 L666 298 L656 252 Z" fill="#f5eed2" opacity=".16" />
          {/* Soft wind-swept storm mist veiling the Tower's base strictly behind the solid middle cliffs. */}
          <path
            filter="url(#mh2-hero-mist-blur)"
            d="M-20 318 C160 296 340 314 525 304 C710 294 890 318 1070 302 C1130 296 1175 298 1220 304 L1220 440 L-20 440 Z"
            fill="url(#mh2-hero-mist)"
          />
        </svg>
        {/* Middle: weathered ancient stone escarpments stepping cleanly down into the windswept valley. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <path
            d="M0 338 L116 322 L212 346 L342 338 L468 378 L632 414 L1200 436 L1200 500 L0 500 Z"
            fill="#3b3a2b"
          />
          <path
            d="M640 500 L788 386 L902 368 L1006 324 L1106 314 L1200 328 L1200 500 Z"
            fill="#26261c"
          />
        </svg>
        {/* Near: deep basalt-olive foreground ledge keeping the title and buttons crisp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 402 L152 396 L284 422 L448 434 L624 444 L802 426 L968 402 L1110 390 L1200 400 L1200 500 L0 500 Z"
            fill="#13140e"
          />
        </svg>
      </>
    );
  }

  if (isFreedom(game)) {
    return (
      <>
        {/* Far: Old Jungle night coast — open horizon under the moon, flanked by coastal islands. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhf1-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#ffe4ad" stopOpacity=".28" />
              <stop offset="55%" stopColor="#ffe4ad" stopOpacity=".08" />
              <stop offset="100%" stopColor="#ffe4ad" stopOpacity="0" />
            </radialGradient>
          </defs>
          <circle cx="880" cy="166" r="160" fill="url(#mhf1-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill="#ffe4ad" opacity=".94" />
          {/* Distant low headland on the left and iconic Old Jungle rocky island on the right. */}
          <path
            d="M0 264 C68 258 138 242 216 244 C286 246 346 272 418 298 L0 298 Z"
            fill="#193d7a"
          />
          <path
            d="M968 298 C1008 276 1034 228 1086 218 C1132 210 1168 228 1200 248 L1200 298 Z"
            fill="#193d7a"
          />
        </svg>
        {/* Middle: calm royal-blue night ocean with subtle horizontal moon reflection. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mhf1-hero-sea" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#22539e" />
              <stop offset="45%" stopColor="#122f63" />
              <stop offset="100%" stopColor="#091a3b" />
            </linearGradient>
            <radialGradient id="mhf1-hero-sheen" cx="50%" cy="0%" r="50%">
              <stop offset="0%" stopColor="#ffe4ad" stopOpacity=".24" />
              <stop offset="60%" stopColor="#ffe4ad" stopOpacity=".08" />
              <stop offset="100%" stopColor="#ffe4ad" stopOpacity="0" />
            </radialGradient>
          </defs>
          <rect x="0" y="296" width="1200" height="204" fill="url(#mhf1-hero-sea)" />
          <rect x="700" y="296" width="360" height="96" fill="url(#mhf1-hero-sheen)" />
          <rect x="822" y="306" width="116" height="5" rx="2.5" fill="#ffe4ad" opacity=".42" />
          <rect x="836" y="320" width="88" height="4.5" rx="2.25" fill="#ffe4ad" opacity=".32" />
          <rect x="818" y="335" width="124" height="4" rx="2" fill="#ffe4ad" opacity=".24" />
          <rect x="844" y="352" width="72" height="3.5" rx="1.75" fill="#ffe4ad" opacity=".18" />
          <rect x="828" y="370" width="104" height="3" rx="1.5" fill="#ffe4ad" opacity=".12" />
        </svg>
        {/* Near: dark rocky coastal shoreline framing the moonlit bay. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 398 C128 386 246 404 374 426 C524 452 674 446 828 430 C962 416 1084 396 1200 408 L1200 500 L0 500 Z"
            fill="#061126"
          />
        </svg>
      </>
    );
  }

  if (isFreedom2(game)) {
    return (
      <>
        {/* Far: bright glacier peaks with exact-edge snow caps and a golden-yellow sun in the same spot. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhf2-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#ffe89a" stopOpacity=".28" />
              <stop offset="55%" stopColor="#ffe89a" stopOpacity=".08" />
              <stop offset="100%" stopColor="#ffe89a" stopOpacity="0" />
            </radialGradient>
          </defs>
          <circle cx="880" cy="166" r="155" fill="url(#mhf2-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill="#ffd966" opacity=".95" />
          <path d="M0 340 L125 225 L220 295 L350 165 L485 275 L610 155 L745 285 L970 220 L1085 150 L1200 245 L1200 500 L0 500 Z" fill="#5da9d1" opacity=".92" />
          <path d="M350 165 L383.8 192.5 L368 188 L350 198 L334 189 L317.5 197.5 Z" fill="#eaf8ff" opacity=".78" />
          <path d="M610 155 L645.1 188.8 L628 183 L610 193 L593 182 L577.5 186.2 Z" fill="#eaf8ff" opacity=".82" />
          <path d="M1085 150 L1117.2 176.6 L1101 171 L1085 179 L1069 169 L1052.8 169.6 Z" fill="#eaf8ff" opacity=".78" />
        </svg>
        {/* Middle: clean sharp glacier ridge without snow caps. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <path d="M0 395 L130 305 L245 365 L370 255 L495 355 L635 270 L775 370 L945 260 L1075 350 L1200 300 L1200 500 L0 500 Z" fill="#286790" />
        </svg>
        {/* Near: deep glacier foreground bank keeping the white title legible. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path d="M0 442 L115 398 L235 432 L365 388 L495 430 L645 396 L790 438 L940 404 L1085 440 L1200 412 L1200 500 L0 500 Z" fill="#0d2a40" />
        </svg>
      </>
    );
  }

  if (isFreedomUnite(game)) {
    return (
      <>
        {/* Far: steep emerald Great Forest canyon highlands bathed in warm golden rainforest mist. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhfu-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={MHFU_HERO.sun} stopOpacity=".3" />
              <stop offset="55%" stopColor={MHFU_HERO.sun} stopOpacity=".09" />
              <stop offset="100%" stopColor={MHFU_HERO.sun} stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mhfu-hero-haze" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#dff7be" stopOpacity="0" />
              <stop offset="55%" stopColor="#dff7be" stopOpacity=".16" />
              <stop offset="100%" stopColor="#dff7be" stopOpacity="0" />
            </linearGradient>
          </defs>
          <circle cx="880" cy="166" r="160" fill="url(#mhfu-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={MHFU_HERO.sun} opacity=".94" />
          <path
            d="M0 242 C82 222 164 218 258 242 C348 264 432 296 524 282 C618 268 704 228 806 254 C894 276 972 228 1068 188 C1120 166 1164 168 1200 180 L1200 500 L0 500 Z"
            fill={MHFU_HERO.far}
            opacity=".94"
          />
          <rect x="0" y="236" width="1200" height="140" fill="url(#mhfu-hero-haze)" />
        </svg>
        {/* Middle: terraced Great Forest cliffs with cascading twin waterfalls plunging into rising mist and a calm pool. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mhfu-hero-lake" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#338756" />
              <stop offset="52%" stopColor="#16472c" />
              <stop offset="100%" stopColor="#0a2416" />
            </linearGradient>
            <linearGradient id="mhfu-hero-fall" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#a8ecc6" stopOpacity=".52" />
              <stop offset="52%" stopColor="#68c494" stopOpacity=".34" />
              <stop offset="100%" stopColor="#3c966a" stopOpacity=".1" />
            </linearGradient>
            <linearGradient id="mhfu-hero-foam" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#dcffea" stopOpacity=".36" />
              <stop offset="48%" stopColor="#a8ecc6" stopOpacity=".18" />
              <stop offset="100%" stopColor="#72cf9e" stopOpacity="0" />
            </linearGradient>
            <radialGradient id="mhfu-hero-spray" cx="50%" cy="55%" r="50%">
              <stop offset="0%" stopColor="#c4f5d8" stopOpacity=".38" />
              <stop offset="55%" stopColor="#6ec798" stopOpacity=".14" />
              <stop offset="100%" stopColor="#6ec798" stopOpacity="0" />
            </radialGradient>
            <filter id="mhfu-hero-spray-blur" filterUnits="userSpaceOnUse" x="500" y="320" width="580" height="120">
              <feGaussianBlur stdDeviation="11" />
            </filter>
          </defs>
          <rect x="0" y="366" width="1200" height="134" fill="url(#mhfu-hero-lake)" />
          {/* Terraced emerald gorge walls with clean spill lips feeding the cascading waterfalls. */}
          <path
            d="M0 304 C112 294 226 314 342 326 L448 314 L524 288 L594 294 L632 294 L654 288 L678 376 L0 376 Z"
            fill={MHFU_HERO.mid}
          />
          <path
            d="M768 376 L836 336 L898 326 L940 264 L960 268 L984 268 L1012 260 L1086 244 L1152 252 L1200 242 L1200 376 Z"
            fill={MHFU_HERO.mid}
          />
          {/* Soft, misty Great Forest waterfall & slender companion cascade arching gently over the center lip. */}
          <path d="M596 294 L622 294 C627 312 624 350 630 386 L592 386 C598 350 595 312 596 294 Z" fill="url(#mhfu-hero-fall)" />
          <path d="M603 294 L615 294 C617 314 615 352 619 384 L601 384 C604 352 602 314 603 294 Z" fill="url(#mhfu-hero-foam)" />
          <path d="M625 294 L631 294 C633 314 632 352 635 384 L624 384 C626 352 625 314 625 294 Z" fill="url(#mhfu-hero-fall)" opacity=".65" />
          {/* Secondary distant waterfall tumbling softly down the right emerald escarpment. */}
          <path d="M961 268 L977 268 C980 288 978 334 983 374 L957 374 C962 334 960 288 961 268 Z" fill="url(#mhfu-hero-fall)" opacity=".88" />
          <path d="M966 268 L973 268 C974 290 973 334 975 374 L964 374 C966 334 965 290 966 268 Z" fill="url(#mhfu-hero-foam)" />
          <path d="M979 268 L984 268 C985 290 984 334 986 374 L978 374 C979 334 979 290 979 268 Z" fill="url(#mhfu-hero-fall)" opacity=".55" />
          {/* Gentle rising waterfall spray mist and subtle ripples spreading across the calm forest pool. */}
          <g filter="url(#mhfu-hero-spray-blur)">
            <ellipse cx="614" cy="382" rx="76" ry="26" fill="url(#mhfu-hero-spray)" />
            <ellipse cx="972" cy="372" rx="58" ry="22" fill="url(#mhfu-hero-spray)" />
          </g>
          <rect x="576" y="394" width="76" height="2.8" rx="1.4" fill="#b8f2cf" opacity=".24" />
          <rect x="594" y="405" width="42" height="2.2" rx="1.1" fill="#b8f2cf" opacity=".15" />
          <rect x="944" y="388" width="56" height="2.4" rx="1.2" fill="#b8f2cf" opacity=".2" />
          <rect x="956" y="398" width="32" height="2" rx="1" fill="#b8f2cf" opacity=".13" />
        </svg>
        {/* Near: calm dark emerald rainforest foreground framing the bottom cleanly. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 402 C188 388 376 424 584 438 C786 450 988 416 1200 396 L1200 500 L0 500 Z"
            fill={MHFU_HERO.near}
          />
        </svg>
      </>
    );
  }

  if (isMh3(game)) {
    const p = desertPalette(accent, 'hero');
    return (
      <>
        {/* Far: wide Sandy Plains / Great Desert horizon with a distant sandstone mesa & warm heat haze, tinted by the icon. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mh3-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".38" />
              <stop offset="55%" stopColor={p.sun} stopOpacity=".11" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mh3-hero-haze" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.sun} stopOpacity="0" />
              <stop offset="55%" stopColor={p.sun} stopOpacity=".16" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </linearGradient>
          </defs>
          <circle cx="880" cy="166" r="165" fill="url(#mh3-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={p.sun} opacity=".95" />
          {/* Wide, graceful distant Great Desert sand-dune horizon sweeping cleanly beneath the sun. */}
          <path
            d="M0 298 C150 270 300 250 460 264 C610 278 725 308 860 296 C975 286 1085 254 1200 262 L1200 500 L0 500 Z"
            fill={p.far}
            opacity=".92"
          />
          <rect x="0" y="258" width="1200" height="140" fill="url(#mh3-hero-haze)" />
        </svg>
        {/* Middle: asymmetrical wind-sculpted Great Desert dunes all leaning with the same sun & wind direction. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          {/* Lower far-left sweeping dune spanning cleanly across the frame so no cut seam can show. */}
          <path
            d="M0 368 C85 348 168 328 240 326 C385 344 540 378 740 406 L1200 432 L1200 500 L0 500 Z"
            fill={p.mid}
          />
          <path
            d="M240 326 C385 344 540 378 740 406 L1200 432 L1200 500 L168 500 C214 432 208 368 240 326 Z"
            fill={p.midLit}
          />
          {/* Taller dominant Great Desert dune rising cleanly from y=500 beneath the sun, overlapping the left dune cleanly. */}
          <path
            d="M410 500 C535 428 690 314 835 272 C955 292 1082 322 1200 344 L1200 500 Z"
            fill={p.mid}
          />
          <path
            d="M835 272 C955 292 1082 322 1200 344 L1200 500 L720 500 C795 408 785 322 835 272 Z"
            fill={p.midLit}
          />
        </svg>
        {/* Near: asymmetric deep desert-shadow foreground dune keeping the title and buttons sharp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 408 C145 394 280 406 435 432 C585 456 742 444 908 408 C1018 384 1116 380 1200 390 L1200 500 L0 500 Z"
            fill={p.near}
          />
        </svg>
      </>
    );
  }

  if (isMh3u(game)) {
    const heroWave = 'M0 248 C150 234 300 258 450 244 C600 230 750 254 900 242 C1050 230 1130 250 1200 240';
    return (
      <>
        {/* Far: over/under waterline split-shot — golden sun clearly in the sky above, luminous ocean & refracted rays below. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mh3u-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#ffe885" stopOpacity=".36" />
              <stop offset="55%" stopColor="#ffe885" stopOpacity=".1" />
              <stop offset="100%" stopColor="#ffe885" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mh3u-hero-water" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#35c9c2" />
              <stop offset="35%" stopColor="#146e82" />
              <stop offset="100%" stopColor="#062330" />
            </linearGradient>
            <radialGradient id="mh3u-hero-underlight" cx="50%" cy="0%" r="72%">
              <stop offset="0%" stopColor="#dcfff9" stopOpacity=".32" />
              <stop offset="44%" stopColor="#7bf0e5" stopOpacity=".12" />
              <stop offset="100%" stopColor="#7bf0e5" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mh3u-hero-ray" gradientUnits="userSpaceOnUse" x1="860" y1="236" x2="800" y2="418">
              <stop offset="0%" stopColor="#e8fffc" stopOpacity=".36" />
              <stop offset="52%" stopColor="#8bf7ea" stopOpacity=".12" />
              <stop offset="100%" stopColor="#8bf7ea" stopOpacity="0" />
            </linearGradient>
            <filter id="mh3u-hero-ray-blur" filterUnits="userSpaceOnUse" x="660" y="200" width="360" height="260">
              <feGaussianBlur stdDeviation="18" />
            </filter>
            <clipPath id="mh3u-hero-underwater">
              <path d={`${heroWave} L1200 500 L0 500 Z`} />
            </clipPath>
          </defs>
          {/* Warm tropical sun sitting cleanly in the open sky above the waterline. */}
          <circle cx="880" cy="156" r="155" fill="url(#mh3u-hero-glow)" />
          <circle cx="880" cy="156" r="60" fill="#ffe67a" opacity=".95" />
          {/* Underwater body beginning cleanly at the gently undulating waterline. */}
          <path d={`${heroWave} L1200 500 L0 500 Z`} fill="url(#mh3u-hero-water)" />
          {/* Soft diffusing underwater sunlight, whisper-feathered parallel shimmers & canyon walls strictly below the waterline. */}
          <g clipPath="url(#mh3u-hero-underwater)">
            <ellipse cx="872" cy="242" rx="220" ry="170" fill="url(#mh3u-hero-underlight)" />
            <g filter="url(#mh3u-hero-ray-blur)">
              <polygon points="846,236 902,236 842,418 770,418" fill="url(#mh3u-hero-ray)" opacity=".36" />
              <polygon points="790,238 820,238 764,376 728,376" fill="url(#mh3u-hero-ray)" opacity=".24" />
              <polygon points="916,236 938,236 894,362 868,362" fill="url(#mh3u-hero-ray)" opacity=".2" />
            </g>
            {/* Continuous distant underwater canyon walls well below the surface. */}
            <path
              d="M0 302 C108 286 206 306 312 344 C418 382 518 416 640 420 C764 424 868 378 972 332 C1054 296 1128 284 1200 288 L1200 500 L0 500 Z"
              fill="#115c6e"
              opacity=".86"
            />
          </g>
          {/* Crisp luminous highlight along the undulating water surface. */}
          <path d={heroWave} fill="none" stroke="#c8fff8" strokeWidth="3" opacity=".52" />
        </svg>
        {/* Middle: layered underwater reef shelves and delicate rising bubbles strictly beneath the surface. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <path
            d="M0 354 C118 330 226 346 342 380 C458 414 578 424 700 406 C824 388 928 338 1048 326 C1110 320 1160 326 1200 336 L1200 500 L0 500 Z"
            fill="#0b4252"
          />
          <circle cx="176" cy="356" r="4.2" fill="#d8fff9" opacity=".3" />
          <circle cx="190" cy="322" r="2.9" fill="#d8fff9" opacity=".25" />
          <circle cx="170" cy="290" r="2.1" fill="#d8fff9" opacity=".2" />
          <circle cx="184" cy="268" r="1.5" fill="#d8fff9" opacity=".16" />
          <circle cx="482" cy="368" r="4.5" fill="#d8fff9" opacity=".32" />
          <circle cx="468" cy="332" r="3" fill="#d8fff9" opacity=".26" />
          <circle cx="488" cy="298" r="2.2" fill="#d8fff9" opacity=".21" />
          <circle cx="474" cy="272" r="1.6" fill="#d8fff9" opacity=".17" />
          <circle cx="722" cy="348" r="4.2" fill="#d8fff9" opacity=".34" />
          <circle cx="738" cy="312" r="2.8" fill="#d8fff9" opacity=".28" />
          <circle cx="716" cy="282" r="2" fill="#d8fff9" opacity=".22" />
          <circle cx="944" cy="332" r="4.6" fill="#d8fff9" opacity=".32" />
          <circle cx="930" cy="296" r="2.8" fill="#d8fff9" opacity=".25" />
          <circle cx="954" cy="268" r="2" fill="#d8fff9" opacity=".2" />
        </svg>
        {/* Near: deep abyssal seabed shelf framing the bottom cleanly. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 408 C178 396 356 432 558 444 C748 456 930 418 1106 400 C1144 396 1176 400 1200 406 L1200 500 L0 500 Z"
            fill="#051c26"
          />
        </svg>
      </>
    );
  }

  if (isMh3uWiiU(game)) {
    const p = tanziaPalette(accent, 'hero');
    return (
      <>
        {/* Far: wide panoramic Port Tanzia coastal cliffs framing an expansive sea horizon, tinted by the Wii U icon. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="tanzia-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".36" />
              <stop offset="55%" stopColor={p.sun} stopOpacity=".1" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </radialGradient>
          </defs>
          <circle cx="880" cy="166" r="165" fill="url(#tanzia-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={p.sun} opacity=".94" />
          <path
            d="M0 268 C78 256 154 236 242 246 C312 254 374 282 442 306 L0 306 Z"
            fill={p.far}
            opacity=".88"
          />
          <path
            d="M886 306 C958 276 1022 218 1102 184 C1140 168 1172 164 1200 168 L1200 306 Z"
            fill={p.far}
            opacity=".9"
          />
        </svg>
        {/* Middle: broad calm bay with distant Port Tanzia accents (sea-stack beacon & cliffside tusks) & coastal bluffs. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="tanzia-hero-sea" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.seaTop} />
              <stop offset="48%" stopColor={p.seaMid} />
              <stop offset="100%" stopColor={p.seaBot} />
            </linearGradient>
            <radialGradient id="tanzia-hero-sheen" cx="50%" cy="0%" r="50%">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".24" />
              <stop offset="60%" stopColor={p.sun} stopOpacity=".08" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </radialGradient>
            <linearGradient id="tanzia-hero-beam-r" gradientUnits="userSpaceOnUse" x1="548" y1="224" x2="710" y2="258">
              <stop offset="0%" stopColor="#fff4c4" stopOpacity=".4" />
              <stop offset="52%" stopColor="#ffe89c" stopOpacity=".14" />
              <stop offset="100%" stopColor="#ffe89c" stopOpacity="0" />
            </linearGradient>
            <linearGradient id="tanzia-hero-beam-l" gradientUnits="userSpaceOnUse" x1="548" y1="224" x2="464" y2="212">
              <stop offset="0%" stopColor="#fff4c4" stopOpacity=".24" />
              <stop offset="55%" stopColor="#ffe89c" stopOpacity=".08" />
              <stop offset="100%" stopColor="#ffe89c" stopOpacity="0" />
            </linearGradient>
            <radialGradient id="tanzia-hero-lamp" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#fff7d1" stopOpacity=".95" />
              <stop offset="44%" stopColor="#ffe285" stopOpacity=".4" />
              <stop offset="100%" stopColor="#ffe285" stopOpacity="0" />
            </radialGradient>
            <filter id="tanzia-hero-beam-blur" filterUnits="userSpaceOnUse" x="440" y="180" width="300" height="120">
              <feGaussianBlur stdDeviation="3.5" />
            </filter>
          </defs>
          <rect x="0" y="304" width="1200" height="196" fill="url(#tanzia-hero-sea)" />
          <rect x="700" y="304" width="360" height="84" fill="url(#tanzia-hero-sheen)" />
          {/* Distant craggy Port Tanzia sea-stack lighthouse accent with soft beacon rays. */}
          <g filter="url(#tanzia-hero-beam-blur)">
            <polygon points="548,221 710,244 700,274 548,227" fill="url(#tanzia-hero-beam-r)" />
            <polygon points="548,221 468,204 464,220 548,227" fill="url(#tanzia-hero-beam-l)" />
          </g>
          <path
            d="M522 322 L532 296 L538 272 L536 254 L543 230 L553 229 L560 246 L565 268 L563 288 L574 322 Z"
            fill={p.mid}
          />
          <path d="M545 220 L551 220 L552 229 L544 229 Z" fill="#fff2bd" opacity=".94" />
          <path d="M542 220 L548 214 L554 220 Z" fill={p.mid} />
          <circle cx="548" cy="224" r="14" fill="url(#tanzia-hero-lamp)" />
          {/* Compact Port Tanzia cliffside quay with subtle arched giant tusks nestled into the right cliff. */}
          <path d="M1126 254 C1086 242 1044 240 1006 248 C1044 248 1084 254 1128 266 Z" fill={p.mid} />
          <path d="M1126 254 C1086 242 1044 240 1006 248 C1044 244 1086 247 1127 259 Z" fill="#e6f5dc" opacity=".3" />
          <path d="M1118 276 C1080 266 1038 264 1000 272 C1038 272 1078 276 1120 288 Z" fill={p.mid} />
          <path d="M1118 276 C1080 266 1038 264 1000 272 C1038 268 1080 270 1119 281 Z" fill="#e6f5dc" opacity=".28" />
          <path d="M1110 296 C1074 288 1038 286 1004 294 C1038 294 1074 298 1112 308 Z" fill={p.mid} />
          <path d="M1110 296 C1074 288 1038 286 1004 294 C1038 290 1074 292 1111 301 Z" fill="#e6f5dc" opacity=".24" />
          <path
            d="M956 342 L982 328 L1026 326 L1062 296 L1094 252 L1144 220 L1200 206 L1200 352 L946 352 Z"
            fill={p.mid}
          />
          {/* Subtle warm harbor lights and calm water reflections. */}
          <circle cx="988" cy="326" r="6" fill="url(#tanzia-hero-lamp)" opacity=".55" />
          <circle cx="988" cy="326" r="1.8" fill="#fff2bd" />
          <circle cx="1024" cy="324" r="6" fill="url(#tanzia-hero-lamp)" opacity=".55" />
          <circle cx="1024" cy="324" r="1.8" fill="#fff2bd" />
          <circle cx="1056" cy="304" r="6" fill="url(#tanzia-hero-lamp)" opacity=".48" />
          <circle cx="1056" cy="304" r="1.7" fill="#fff2bd" />
          <rect x="536" y="328" width="24" height="2.4" rx="1.2" fill="#ffe89c" opacity=".28" />
          <rect x="976" y="356" width="24" height="2.4" rx="1.2" fill="#ffe89c" opacity=".26" />
          <rect x="1014" y="356" width="20" height="2.2" rx="1.1" fill="#ffe89c" opacity=".22" />
          <rect x="838" y="314" width="84" height="3.6" rx="1.8" fill={p.sun} opacity=".3" />
          <rect x="850" y="326" width="60" height="2.8" rx="1.4" fill={p.sun} opacity=".2" />
          {/* Prominent sweeping coastal headlands leading the natural landscape in the foreground bay. */}
          <path
            d="M0 326 C110 324 220 342 336 368 C382 378 424 388 468 396 L0 396 Z"
            fill={p.mid}
          />
          <path
            d="M972 396 C1048 380 1124 358 1200 346 L1200 396 Z"
            fill={p.mid}
          />
        </svg>
        {/* Near: broad sweeping coastal overlook ridge anchoring the landscape in the foreground. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 388 C164 380 318 408 492 432 C664 454 844 428 1018 396 C1084 384 1146 382 1200 390 L1200 500 L0 500 Z"
            fill={p.near}
          />
        </svg>
      </>
    );
  }

  if (isMh4u(game)) {
    return (
      <>
        {/* Far: Heaven's Mount spires, suspended sky-rock monoliths & golden Shagaru sunbeams above the cloud abyss. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mh4u-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#f7c548" stopOpacity=".34" />
              <stop offset="55%" stopColor="#f7c548" stopOpacity=".09" />
              <stop offset="100%" stopColor="#f7c548" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mh4u-hero-beam" gradientUnits="userSpaceOnUse" x1="868" y1="204" x2="770" y2="356">
              <stop offset="0%" stopColor="#fff3c4" stopOpacity=".18" />
              <stop offset="56%" stopColor="#f7c548" stopOpacity=".06" />
              <stop offset="100%" stopColor="#f7c548" stopOpacity="0" />
            </linearGradient>
            <filter id="mh4u-hero-beam-blur" filterUnits="userSpaceOnUse" x="630" y="160" width="330" height="240">
              <feGaussianBlur stdDeviation="16" />
            </filter>
            <linearGradient id="mh4u-hero-far" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#286770" />
              <stop offset="72%" stopColor="#1b4b54" />
              <stop offset="100%" stopColor="#13363e" />
            </linearGradient>
          </defs>
          <circle cx="880" cy="166" r="160" fill="url(#mh4u-hero-glow)" />
          <g filter="url(#mh4u-hero-beam-blur)">
            <path d="M848 206 L898 208 L818 354 L754 354 Z" fill="url(#mh4u-hero-beam)" opacity=".72" />
            <path d="M806 202 L834 206 L726 346 L688 346 Z" fill="url(#mh4u-hero-beam)" opacity=".46" />
          </g>
          <circle cx="880" cy="166" r="62" fill="#f7c548" opacity=".95" />
          {/* Asymmetric, steep Heaven's Mount spires framing a wide sky abyss over the clouds. */}
          <path
            d="M0 326 L88 262 L148 274 L218 214 L274 252 L352 142 L416 218 L452 214 L548 455 L900 455 L1086 138 L1144 186 L1176 184 L1200 218 L1200 500 L0 500 Z"
            fill="url(#mh4u-hero-far)"
          />
          {/* Exact-edge golden sun-rim facets on the tallest Heaven's Mount spires. */}
          <path d="M352 142 L416 218 L392 216 L350 166 Z" fill="#f7c548" opacity=".22" />
          <path d="M1086 138 L1052 196 L1070 194 L1088 158 Z" fill="#f7c548" opacity=".24" />
          {/* Iconic suspended Heaven's Mount floating sky-rock monoliths & crumbling stone shards. */}
          <path d="M574 190 L592 176 L622 174 L646 184 L652 198 L636 220 L620 250 L608 254 L596 226 L578 206 Z" fill="url(#mh4u-hero-far)" />
          <path d="M574 190 L592 176 L604 196 L608 254 L596 226 L578 206 Z" fill="#13363e" opacity=".48" />
          <path d="M622 174 L646 184 L652 198 L636 220 L620 250 L624 220 L638 196 L632 186 Z" fill="#f7c548" opacity=".24" />
          <path d="M544 218 L556 212 L566 218 L560 232 L548 228 Z" fill="url(#mh4u-hero-far)" opacity=".88" />
          <path d="M664 214 L676 210 L682 218 L674 232 L666 226 Z" fill="url(#mh4u-hero-far)" opacity=".86" />
          <path d="M938 242 L958 232 L982 236 L994 248 L978 272 L966 292 L954 274 L942 256 Z" fill="url(#mh4u-hero-far)" />
          <path d="M982 236 L994 248 L978 272 L966 292 L968 264 L978 248 Z" fill="#13363e" opacity=".46" />
          <path d="M958 232 L938 242 L942 256 L954 274 L956 254 L952 244 L966 236 Z" fill="#f7c548" opacity=".24" />
          <path d="M916 260 L926 256 L930 264 L922 272 Z" fill="url(#mh4u-hero-far)" opacity=".82" />
        </svg>
        {/* Middle: layered sun-kissed Sea of Clouds & stepped Sanctuary cliff with ruined ancient stone gateway. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mh4u-hero-cloud-gold" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#fff0c9" stopOpacity=".46" />
              <stop offset="54%" stopColor="#d4ebe4" stopOpacity=".18" />
              <stop offset="100%" stopColor="#153b45" stopOpacity="0" />
            </linearGradient>
            <linearGradient id="mh4u-hero-cloud" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#e8f7f0" stopOpacity=".56" />
              <stop offset="56%" stopColor="#9cd1cc" stopOpacity=".24" />
              <stop offset="100%" stopColor="#153b45" stopOpacity="0" />
            </linearGradient>
            <filter id="mh4u-hero-cloud-blur" filterUnits="userSpaceOnUse" x="-40" y="275" width="1280" height="240">
              <feGaussianBlur stdDeviation="8" />
            </filter>
          </defs>
          {/* Soft two-tier Sea of Clouds glowing warmly beneath the golden sunbeams, strictly behind the solid cliffs. */}
          <path
            filter="url(#mh4u-hero-cloud-blur)"
            d="M-20 330 C95 304 220 318 350 326 C485 334 610 296 745 308 C875 320 990 336 1110 310 C1155 302 1190 308 1220 316 L1220 460 L-20 460 Z"
            fill="url(#mh4u-hero-cloud-gold)"
          />
          <path
            filter="url(#mh4u-hero-cloud-blur)"
            d="M-20 356 C120 332 245 344 375 358 C510 372 640 328 775 338 C905 348 1020 364 1140 342 C1175 336 1200 338 1220 344 L1220 500 L-20 500 Z"
            fill="url(#mh4u-hero-cloud)"
          />
          {/* Solid stepped Sanctuary cliffs rising cleanly in front of the cloud sea. */}
          <path
            d="M0 322 L92 318 L158 346 L242 342 L340 376 L468 430 L548 500 L0 500 Z"
            fill="#143943"
          />
          <path
            d="M700 500 L790 388 L848 362 L970 362 L1034 320 L1132 314 L1200 328 L1200 500 Z"
            fill="#143943"
          />
          {/* Ancient ruined Sanctuary stone gateway, broken pillars & central monolith overlooking the cloud sea. */}
          <path d="M854 364 L860 356 L958 356 L964 364 Z" fill="#143943" />
          <path d="M866 358 L870 302 L882 302 L884 358 Z" fill="#143943" />
          <path d="M860 302 L862 294 L896 294 L892 302 Z" fill="#143943" />
          <path d="M866 294 L868 288 L886 288 L888 294 Z" fill="#143943" />
          <path d="M926 358 L928 296 L940 296 L944 358 Z" fill="#143943" />
          <path d="M912 296 L916 288 L948 288 L950 296 Z" fill="#143943" />
          <path d="M922 288 L924 282 L942 282 L944 288 Z" fill="#143943" />
          <path d="M898 358 L901 334 L908 330 L914 338 L915 358 Z" fill="#143943" />
          <path d="M868 288 L886 288 L887 291 L867 291 Z" fill="#f7c548" opacity=".24" />
          <path d="M862 294 L896 294 L894.5 297 L861.2 297 Z" fill="#f7c548" opacity=".24" />
          <path d="M879 302 L882 302 L884 356 L881 356 Z" fill="#f7c548" opacity=".22" />
          <path d="M924 282 L942 282 L943 285 L923 285 Z" fill="#f7c548" opacity=".24" />
          <path d="M916 288 L948 288 L948.8 291 L914.5 291 Z" fill="#f7c548" opacity=".24" />
          <path d="M928 296 L931 296 L929 356 L926.1 356 Z" fill="#f7c548" opacity=".22" />
          <path d="M901 334 L908 330 L908 333 L903 336 L900.5 356 L898.3 356 Z" fill="#f7c548" opacity=".2" />
        </svg>
        {/* Near: crisp stepped Sanctuary cliff rim keeping the title and buttons sharp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 404 L145 398 L268 424 L435 436 L620 444 L805 426 L980 406 L1115 392 L1200 404 L1200 500 L0 500 Z"
            fill="#09191f"
          />
        </svg>
      </>
    );
  }

  if (isMhgu(game)) {
    return (
      <>
        {/* Far: Ruined Pinnacle highland peaks under a crimson-violet twilight sky with a subtle shooting comet streak. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhgu-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#ffb499" stopOpacity=".38" />
              <stop offset="55%" stopColor="#ff6b7a" stopOpacity=".12" />
              <stop offset="100%" stopColor="#ff6b7a" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mhgu-hero-haze" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#ff9c80" stopOpacity="0" />
              <stop offset="55%" stopColor="#ff7a70" stopOpacity=".18" />
              <stop offset="100%" stopColor="#ff7a70" stopOpacity="0" />
            </linearGradient>
            <linearGradient id="mhgu-hero-comet-glow" gradientUnits="userSpaceOnUse" x1="525" y1="186" x2="752" y2="132">
              <stop offset="0%" stopColor="#ff3b5c" stopOpacity="0" />
              <stop offset="58%" stopColor="#ff4769" stopOpacity=".42" />
              <stop offset="100%" stopColor="#ff94a2" stopOpacity=".72" />
            </linearGradient>
            <linearGradient id="mhgu-hero-comet" gradientUnits="userSpaceOnUse" x1="525" y1="186" x2="752" y2="132">
              <stop offset="0%" stopColor="#ff4769" stopOpacity="0" />
              <stop offset="62%" stopColor="#ff6b7d" stopOpacity=".72" />
              <stop offset="100%" stopColor="#fff2f4" stopOpacity=".98" />
            </linearGradient>
            <radialGradient id="mhgu-hero-comet-head" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#fff5f7" stopOpacity=".95" />
              <stop offset="40%" stopColor="#ff5c72" stopOpacity=".5" />
              <stop offset="100%" stopColor="#ff3b5c" stopOpacity="0" />
            </radialGradient>
            <filter id="mhgu-hero-comet-blur" filterUnits="userSpaceOnUse" x="500" y="100" width="280" height="114">
              <feGaussianBlur stdDeviation="4" />
            </filter>
          </defs>
          <circle cx="880" cy="166" r="165" fill="url(#mhgu-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill="#ffd9b0" opacity=".95" />
          {/* Subtle crimson Valstrax comet streak cutting high across the open twilight sky. */}
          <line x1="525" y1="186" x2="752" y2="132" stroke="url(#mhgu-hero-comet-glow)" strokeWidth="10" strokeLinecap="round" filter="url(#mhgu-hero-comet-blur)" />
          <polygon points="525,186 751.5,130 752.5,134" fill="url(#mhgu-hero-comet)" />
          <circle cx="752" cy="132" r="9.5" fill="url(#mhgu-hero-comet-head)" />
          <circle cx="752" cy="132" r="2.4" fill="#fff5f7" opacity=".95" />
          {/* Distant Ruined Pinnacle highland peaks framing a wide open twilight saddle. */}
          <path
            d="M0 302 L76 266 L142 280 L236 220 L304 256 L364 244 L426 196 L468 192 L548 278 L642 316 L756 312 L864 286 L962 248 L1046 180 L1106 218 L1148 208 L1200 244 L1200 500 L0 500 Z"
            fill="#662140"
            opacity=".92"
          />
          <path d="M468 192 L548 278 L526 276 L462 206 Z" fill="#ff9c80" opacity=".2" />
          <path d="M1046 180 L962 248 L984 246 L1050 198 Z" fill="#ff9c80" opacity=".22" />
          <rect x="0" y="260" width="1200" height="140" fill="url(#mhgu-hero-haze)" />
        </svg>
        {/* Middle: layered Ruined Pinnacle cliff massifs stepping cleanly into deep twilight plum. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <path
            d="M0 342 L94 316 L186 334 L288 288 L374 314 L496 364 L660 398 L1200 426 L1200 500 L0 500 Z"
            fill="#4d1838"
          />
          <path
            d="M580 500 L728 386 L834 342 L916 322 L1018 266 L1094 276 L1156 254 L1200 280 L1200 500 Z"
            fill="#2d0d24"
          />
          <path d="M1018 266 L916 322 L834 342 L858 342 L924 326 L1020 278 Z" fill="#ff9c80" opacity=".14" />
        </svg>
        {/* Near: crisp stepped obsidian-plum summit cliff keeping the title and buttons sharp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 404 L128 394 L238 416 L388 430 L562 444 L738 432 L898 408 L1044 388 L1138 396 L1200 386 L1200 500 L0 500 Z"
            fill="#140718"
          />
        </svg>
      </>
    );
  }

  if (isMh1(game)) {
    return (
      <>
        {/* Far: the launcher's original mountain silhouette in cohesive Rathalos crimson-copper dusk. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mh1-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={MH1_HERO.sun} stopOpacity=".36" />
              <stop offset="55%" stopColor="#f08c4a" stopOpacity=".11" />
              <stop offset="100%" stopColor="#f08c4a" stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mh1-hero-far" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#612419" />
              <stop offset="68%" stopColor="#431710" />
              <stop offset="100%" stopColor="#2e0f0a" />
            </linearGradient>
            <linearGradient id="mh1-hero-haze" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#f0b678" stopOpacity="0" />
              <stop offset="55%" stopColor="#e89458" stopOpacity=".14" />
              <stop offset="100%" stopColor="#e89458" stopOpacity="0" />
            </linearGradient>
          </defs>
          <circle cx="880" cy="166" r="165" fill="url(#mh1-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={MH1_HERO.sun} opacity=".95" />
          <path
            d="M0 330 L160 210 L280 290 L420 150 L560 280 L700 190 L860 300 L1000 170 L1200 280 L1200 500 L0 500 Z"
            fill="url(#mh1-hero-far)"
            opacity=".94"
          />
          <path d="M160 210 L244 266 L222 265 L160 226 Z" fill="#ffbe73" opacity=".14" />
          <path d="M420 150 L525 247.5 L498 245 L420 172 Z" fill="#ffbe73" opacity=".18" />
          <path d="M700 190 L812 267 L788 264 L700 212 Z" fill="#ffc47a" opacity=".2" />
          <path d="M1000 170 L895 267.5 L922 264 L1000 194 Z" fill="#ffc47a" opacity=".22" />
          <rect x="0" y="255" width="1200" height="140" fill="url(#mh1-hero-haze)" />
        </svg>
        {/* Middle: original jagged ridge with exact-edge sunlit slopes and signature peak caps. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mh1-hero-mid" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#421810" />
              <stop offset="100%" stopColor="#260d09" />
            </linearGradient>
          </defs>
          <path
            d="M0 390 L140 300 L250 360 L390 250 L520 350 L640 290 L780 380 L930 280 L1080 360 L1200 320 L1200 500 L0 500 Z"
            fill="url(#mh1-hero-mid)"
          />
          <path d="M390 250 L468 310 L452 308 L390 264 Z" fill="#ffbe73" opacity=".12" />
          <path d="M930 280 L855 330 L870 328 L930 292 Z" fill="#ffbe73" opacity=".12" />
          <path d="M390 250 L420 273.1 L405 270 L390 262 L372 264.1 Z" fill={MH1_HERO.sun} opacity=".52" />
          <path d="M930 280 L955 293.3 L940 296 L930 289 L914 290.7 Z" fill={MH1_HERO.sun} opacity=".46" />
        </svg>
        {/* Near: original foreground ridge keeping the title and buttons crisp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 440 L120 400 L230 430 L360 380 L470 425 L610 395 L760 440 L900 410 L1050 445 L1200 415 L1200 500 L0 500 Z"
            fill={MH1_HERO.near}
          />
        </svg>
      </>
    );
  }

  const p = paletteFromAccent(accent, 'hero');
  if (isPortable3rd(game)) {
    return (
      <>
        {/* Far: clean Misty Peaks karst domes veiled at their base in soft drifting mountain mist. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhp3-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".3" />
              <stop offset="55%" stopColor={p.sun} stopOpacity=".09" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mhp3-hero-mist" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".24" />
              <stop offset="58%" stopColor={p.sun} stopOpacity=".09" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </linearGradient>
            <filter id="mhp3-hero-mist-blur" filterUnits="userSpaceOnUse" x="-40" y="230" width="1280" height="190">
              <feGaussianBlur stdDeviation="12" />
            </filter>
          </defs>
          <circle cx="880" cy="166" r="160" fill="url(#mhp3-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={p.sun} opacity=".92" />
          <path
            d="M0 350 C45 342 85 268 145 190 C185 138 238 142 272 204 C308 268 338 308 380 300 C422 292 446 150 502 142 C558 134 584 252 636 286 C684 316 728 242 786 248 C840 254 888 326 948 318 C1004 310 1028 166 1084 162 C1136 158 1166 250 1200 282 L1200 500 L0 500 Z"
            fill={p.far}
            opacity=".88"
          />
          <path
            filter="url(#mhp3-hero-mist-blur)"
            d="M-20 306 C150 282 320 314 510 298 C700 282 860 318 1030 296 C1105 286 1160 292 1220 300 L1220 420 L-20 420 Z"
            fill="url(#mhp3-hero-mist)"
          />
        </svg>
        {/* Middle: serene mountain stream (Keiryu), hilltop Yukumo torii gate & arched Area-3 wooden bridge. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mhp3-hero-mist-mid" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".2" />
              <stop offset="60%" stopColor={p.sun} stopOpacity=".07" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </linearGradient>
            <filter id="mhp3-hero-mist-mid-blur" filterUnits="userSpaceOnUse" x="-40" y="275" width="1280" height="150">
              <feGaussianBlur stdDeviation="9" />
            </filter>
            <linearGradient id="mhp3-hero-stream" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.far} />
              <stop offset="52%" stopColor={p.mid} />
              <stop offset="100%" stopColor={p.near} />
            </linearGradient>
            <radialGradient id="mhp3-hero-sheen" cx="50%" cy="0%" r="50%">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".24" />
              <stop offset="60%" stopColor={p.sun} stopOpacity=".07" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </radialGradient>
          </defs>
          <path
            filter="url(#mhp3-hero-mist-mid-blur)"
            d="M-20 338 C160 318 340 342 540 330 C740 318 920 344 1100 326 C1150 321 1185 324 1220 328 L1220 420 L-20 420 Z"
            fill="url(#mhp3-hero-mist-mid)"
          />
          <rect x="0" y="356" width="1200" height="144" fill="url(#mhp3-hero-stream)" />
          <rect x="700" y="356" width="360" height="64" fill="url(#mhp3-hero-sheen)" />
          {/* Curved Japanese torii gate perched quietly on the mid-left misty overlook ridge. */}
          <path d="M492 316 L496 277 L500 277 L498 316 Z" fill={p.mid} />
          <path d="M514 316 L512 277 L516 277 L520 316 Z" fill={p.mid} />
          <path d="M485 284 L527 284 L526 288 L486 288 Z" fill={p.mid} />
          <path d="M504 275 L508 275 L508 284 L504 284 Z" fill={p.mid} />
          <path d="M478 272 C494 277 518 277 534 272 L532 278 C516 281 496 281 480 278 Z" fill={p.mid} />
          {/* Sweeping misty banks framing the tranquil mountain stream. */}
          <path
            d="M0 342 C96 314 198 308 306 322 C384 332 442 310 506 310 C566 310 618 346 676 374 L0 374 Z"
            fill={p.mid}
          />
          <path
            d="M794 374 C862 346 938 308 1024 304 C1094 300 1152 314 1200 326 L1200 374 Z"
            fill={p.mid}
          />
          {/* Graceful arched Area-3 wooden bridge spanning cleanly between both riverbanks. */}
          <path d="M648 368 Q734 342 820 368 L820 374 Q734 350 648 374 Z" fill={p.mid} />
          <path d="M654 361 Q734 335 814 361" fill="none" stroke={p.mid} strokeWidth="2.4" strokeLinecap="round" />
          <rect x="673" y="356" width="2.4" height="10" fill={p.mid} />
          <rect x="703" y="349" width="2.4" height="10" fill={p.mid} />
          <rect x="733" y="346" width="2.4" height="10" fill={p.mid} />
          <rect x="763" y="349" width="2.4" height="10" fill={p.mid} />
          <rect x="793" y="356" width="2.4" height="10" fill={p.mid} />
          <rect x="695" y="358" width="3" height="24" fill={p.mid} />
          <rect x="771" y="358" width="3" height="24" fill={p.mid} />
          <rect x="702" y="384" width="66" height="2.8" rx="1.4" fill={p.sun} opacity=".22" />
          <rect x="716" y="394" width="38" height="2.2" rx="1.1" fill={p.sun} opacity=".14" />
        </svg>
        {/* Near: calm, rounded foreground hills keeping the title and buttons crisp. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 416 C126 392 252 404 388 428 C518 450 656 432 794 422 C932 412 1068 394 1200 408 L1200 500 L0 500 Z"
            fill={p.near}
          />
        </svg>
      </>
    );
  }
  return (
    <>
      <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
        <defs>
          <radialGradient id="fallback-hero-glow" cx="50%" cy="50%" r="50%">
            <stop offset="0%" stopColor={p.sun} stopOpacity=".26" />
            <stop offset="55%" stopColor={p.sun} stopOpacity=".08" />
            <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
          </radialGradient>
        </defs>
        <circle cx="880" cy="166" r="155" fill="url(#fallback-hero-glow)" />
        <circle cx="880" cy="166" r="62" fill={p.sun} opacity=".92" />
        <path d="M0 330 L160 210 L280 290 L420 150 L560 280 L700 190 L860 300 L1000 170 L1200 280 L1200 500 L0 500 Z" fill={p.far} opacity=".85" />
      </svg>
      <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
        <path d="M0 390 L140 300 L250 360 L390 250 L520 350 L640 290 L780 380 L930 280 L1080 360 L1200 320 L1200 500 L0 500 Z" fill={p.mid} />
        <path d="M390 250 L420 272 L405 270 L390 262 L372 270 Z" fill={p.sun} opacity=".7" />
        <path d="M930 280 L955 300 L940 297 L930 290 L914 298 Z" fill={p.sun} opacity=".6" />
      </svg>
      <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
        <path d="M0 440 L120 400 L230 430 L360 380 L470 425 L610 395 L760 440 L900 410 L1050 445 L1200 415 L1200 500 L0 500 Z" fill={p.near} />
      </svg>
    </>
  );
}

/** The portrait scene on a Library card. */
export function CardScenery({ game, accent }: { game: Game; accent?: string }) {
  if (isMhg(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mhg-card-smoke" x1="0" y1="1" x2="0.4" y2="0">
            <stop offset="0%" stopColor="#d2e4e6" stopOpacity=".34" />
            <stop offset="56%" stopColor="#9ab7c0" stopOpacity=".14" />
            <stop offset="100%" stopColor="#9ab7c0" stopOpacity="0" />
          </linearGradient>
          <linearGradient id="mhg-card-flow" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#ffe28a" />
            <stop offset="34%" stopColor="#ff8c30" />
            <stop offset="100%" stopColor="#e6531c" />
          </linearGradient>
          <filter id="mhg-card-smoke-blur" filterUnits="userSpaceOnUse" x="50" y="96" width="180" height="114">
            <feGaussianBlur stdDeviation="6.5" />
          </filter>
          <linearGradient id="mhg-card-magma" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#ffcb6b" />
            <stop offset="30%" stopColor="#ff7c29" />
            <stop offset="72%" stopColor="#c93816" />
            <stop offset="100%" stopColor="#59160c" />
          </linearGradient>
        </defs>
        <circle cx="210" cy="110" r="34" fill="#ffad5c" opacity=".92" />
        {/* Far: subtle cool volcanic smoke drifting up-right from the caldera, avoiding muddy orange-on-blue blur. */}
        <path
          filter="url(#mhg-card-smoke-blur)"
          d="M88 188 C86 160 112 138 152 124 C178 116 200 118 214 128 C192 138 170 152 154 168 C142 178 136 184 132 188 Z"
          fill="url(#mhg-card-smoke)"
        />
        <path
          d="M0 246 L34 228 C54 214 68 196 78 176 L96 187 L130 187 L148 179 C164 198 184 218 214 232 C244 242 272 228 300 220 L300 400 L0 400 Z"
          fill="#2b3f4f"
        />
        <path d="M148 179 C164 198 184 218 214 232 L192 230 C170 214 156 198 144 186 Z" fill="#ffbe7a" opacity=".14" />
        {/* Crisp flat-vector lava cascade pouring directly out of the crater notch down into the gorge. */}
        <path
          d="M96 187 L130 187 L123 196 L125 212 L114 234 L132 260 L138 286 L108 286 L114 260 L102 235 L110 212 L104 196 Z"
          fill="url(#mhg-card-flow)"
        />
        <path
          d="M105 187 L121 187 L118 196 L120 212 L110 234 L124 260 L128 286 L116 286 L120 260 L107 235 L113 212 L109 196 Z"
          fill="#ffe69c"
          opacity=".62"
        />
        {/* Mid: solid basalt canyon cliffs parting cleanly at the volcano base to channel the lava. */}
        <rect x="40" y="274" width="212" height="126" fill="url(#mhg-card-magma)" />
        <path d="M0 248 L52 254 L100 274 L84 292 L60 314 L44 400 L0 400 Z" fill="#182735" />
        <path d="M148 274 L212 256 L264 252 L300 248 L300 400 L248 400 L226 314 L188 292 Z" fill="#182735" />
        <path d="M102 314 L134 304 L176 306 L200 316 L186 322 L112 322 Z" fill="#101b26" />
        {/* Near: deep obsidian-slate basalt foreground rim keeping the title sharp. */}
        <path
          d="M0 326 L74 318 L148 340 L226 324 L300 316 L300 400 L0 400 Z"
          fill="#090f16"
        />
      </svg>
    );
  }

  if (isMh2(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mh2-card-mist" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#ebe5d1" stopOpacity=".46" />
            <stop offset="56%" stopColor="#a39f8c" stopOpacity=".16" />
            <stop offset="100%" stopColor="#3b3d32" stopOpacity="0" />
          </linearGradient>
          <filter id="mh2-card-mist-blur" x="-10%" y="-25%" width="120%" height="150%">
            <feGaussianBlur stdDeviation="5" />
          </filter>
        </defs>
        <circle cx="210" cy="110" r="34" fill="#f5eed2" opacity=".94" />
        {/* Far: ancient tapering Tower rising clear of the top-left corner and left of the pale storm sun. */}
        <path
          d="M0 240 L44 226 L68 236 L76 206 L84 205 L89 170 L95 169 L98 136 L109 135 L112 142 L122 141 L125 133 L134 134 L137 169 L143 170 L148 205 L156 206 L164 242 L214 248 L266 218 L300 226 L300 400 L0 400 Z"
          fill="#5e5b46"
          opacity=".94"
        />
        <path d="M134 134 L137 169 L129 169 L127 135 Z" fill="#f5eed2" opacity=".24" />
        <path d="M143 170 L148 205 L139 205 L136 170 Z" fill="#f5eed2" opacity=".2" />
        <path d="M156 206 L164 242 L154 242 L148 206 Z" fill="#f5eed2" opacity=".16" />
        {/* Soft Kushala wind-mist veiling the base of the Tower strictly behind the solid middle cliffs. */}
        <path
          filter="url(#mh2-card-mist-blur)"
          d="M-10 246 C58 234 128 248 198 240 C248 234 282 240 310 246 L310 340 L-10 340 Z"
          fill="url(#mh2-card-mist)"
        />
        {/* Mid: weathered ancient highland cliff ledges. */}
        <path d="M0 268 L58 258 L118 282 L188 302 L252 292 L300 280 L300 400 L0 400 Z" fill="#3b3a2b" />
        <path d="M120 400 L186 336 L242 290 L282 282 L300 288 L300 400 Z" fill="#26261c" />
        {/* Near: deep basalt-olive foreground ledge keeping the title sharp. */}
        <path d="M0 326 L76 318 L154 336 L236 322 L300 314 L300 400 L0 400 Z" fill="#13140e" />
      </svg>
    );
  }

  if (isFreedom(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mhf1-card-sea" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#22539e" />
            <stop offset="50%" stopColor="#112d60" />
            <stop offset="100%" stopColor="#081736" />
          </linearGradient>
          <radialGradient id="mhf1-card-sheen" cx="50%" cy="0%" r="50%">
            <stop offset="0%" stopColor="#ffe4ad" stopOpacity=".24" />
            <stop offset="60%" stopColor="#ffe4ad" stopOpacity=".08" />
            <stop offset="100%" stopColor="#ffe4ad" stopOpacity="0" />
          </radialGradient>
        </defs>
        <circle cx="210" cy="110" r="34" fill="#ffe4ad" />
        {/* Far: iconic Old Jungle coastal island on the left, open sea horizon under the moon. */}
        <path
          d="M0 202 C28 190 52 178 86 184 C118 190 136 226 164 244 L0 244 Z"
          fill="#193d7a"
        />
        <path
          d="M254 244 C268 234 282 224 300 222 L300 244 Z"
          fill="#193d7a"
        />
        {/* Mid: calm royal-blue night ocean with subtle horizontal moon reflection. */}
        <rect x="0" y="242" width="300" height="158" fill="url(#mhf1-card-sea)" />
        <rect x="130" y="242" width="160" height="60" fill="url(#mhf1-card-sheen)" />
        <rect x="178" y="252" width="64" height="3.5" rx="1.75" fill="#ffe4ad" opacity=".44" />
        <rect x="188" y="264" width="44" height="3" rx="1.5" fill="#ffe4ad" opacity=".32" />
        <rect x="174" y="276" width="72" height="2.6" rx="1.3" fill="#ffe4ad" opacity=".22" />
        <rect x="192" y="290" width="36" height="2.4" rx="1.2" fill="#ffe4ad" opacity=".14" />
        {/* Near: dark rocky coastal shoreline. */}
        <path
          d="M0 322 C64 304 128 318 194 330 C236 338 272 320 300 314 L300 400 L0 400 Z"
          fill="#061126"
        />
      </svg>
    );
  }

  if (isFreedom2(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <circle cx="210" cy="110" r="34" fill="#ffd966" />
        {/* Far: two clean glacier peaks with exact-edge snow caps, leaving an open pass under the sun. */}
        <path d="M0 266 L108 148 L186 246 L254 176 L300 228 L300 400 L0 400 Z" fill="#3f8eb9" />
        <path d="M108 148 L129.8 175.4 L117 169 L108 178 L96 168 L81 177.5 Z" fill="#eaf8ff" opacity=".82" />
        <path d="M254 176 L269.6 193.7 L260 190 L254 197 L245 190 L233.6 197 Z" fill="#eaf8ff" opacity=".76" />
        {/* Near: clean deep glacier ridge without snow caps. */}
        <path d="M0 326 L78 294 L152 322 L238 286 L300 314 L300 400 L0 400 Z" fill="#0d2a40" />
      </svg>
    );
  }

  if (isFreedomUnite(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mhfu-card-lake" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#338756" />
            <stop offset="52%" stopColor="#16472c" />
            <stop offset="100%" stopColor="#0a2416" />
          </linearGradient>
          <linearGradient id="mhfu-card-fall" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#a8ecc6" stopOpacity=".52" />
            <stop offset="54%" stopColor="#68c494" stopOpacity=".34" />
            <stop offset="100%" stopColor="#3c966a" stopOpacity=".1" />
          </linearGradient>
          <linearGradient id="mhfu-card-foam" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#dcffea" stopOpacity=".36" />
            <stop offset="50%" stopColor="#a8ecc6" stopOpacity=".18" />
            <stop offset="100%" stopColor="#72cf9e" stopOpacity="0" />
          </linearGradient>
          <radialGradient id="mhfu-card-spray" cx="50%" cy="55%" r="50%">
            <stop offset="0%" stopColor="#c4f5d8" stopOpacity=".38" />
            <stop offset="56%" stopColor="#6ec798" stopOpacity=".14" />
            <stop offset="100%" stopColor="#6ec798" stopOpacity="0" />
          </radialGradient>
          <filter id="mhfu-card-spray-blur" filterUnits="userSpaceOnUse" x="50" y="255" width="240" height="75">
            <feGaussianBlur stdDeviation="6" />
          </filter>
        </defs>
        <circle cx="210" cy="110" r="34" fill={MHFU_CARD.sun} opacity=".94" />
        {/* Far: steep emerald Great Forest canyon highlands. */}
        <path
          d="M0 212 C42 204 82 222 126 238 C166 252 206 218 254 194 C272 186 288 184 300 188 L300 400 L0 400 Z"
          fill={MHFU_CARD.far}
          opacity=".94"
        />
        {/* Mid: terraced emerald cliffs, soft misty waterfalls, rising spray & crystalline pool. */}
        <rect x="0" y="284" width="300" height="116" fill="url(#mhfu-card-lake)" />
        <path d="M0 248 L56 238 L86 226 L104 232 L128 232 L144 226 L158 292 L0 292 Z" fill={MHFU_CARD.mid} />
        <path d="M194 292 L218 258 L236 220 L250 220 L264 214 L300 206 L300 292 Z" fill={MHFU_CARD.mid} />
        <path d="M106 232 L122 232 C125 248 123 272 127 294 L102 294 C106 272 105 248 106 232 Z" fill="url(#mhfu-card-fall)" />
        <path d="M111 232 L117 232 C118 248 117 272 119 294 L109 294 C111 272 110 248 111 232 Z" fill="url(#mhfu-card-foam)" />
        <path d="M123 232 L127 232 C128 248 127 272 129 294 L122 294 C123 272 123 248 123 232 Z" fill="url(#mhfu-card-fall)" opacity=".62" />
        <path d="M237 220 L248 220 C250 240 249 268 251 292 L235 292 C237 268 236 240 237 220 Z" fill="url(#mhfu-card-fall)" opacity=".88" />
        <path d="M241 220 L245 220 C246 240 245 268 246 292 L240 292 C241 268 240 240 241 220 Z" fill="url(#mhfu-card-foam)" />
        <g filter="url(#mhfu-card-spray-blur)">
          <ellipse cx="116" cy="294" rx="34" ry="13" fill="url(#mhfu-card-spray)" />
          <ellipse cx="243" cy="290" rx="26" ry="11" fill="url(#mhfu-card-spray)" />
        </g>
        <rect x="96" y="302" width="40" height="2.2" rx="1.1" fill="#b8f2cf" opacity=".22" />
        <rect x="228" y="298" width="28" height="2" rx="1" fill="#b8f2cf" opacity=".18" />
        {/* Near: calm dark emerald rainforest foreground keeping the title sharp. */}
        <path
          d="M0 322 C76 312 152 338 228 324 C258 318 282 312 300 308 L300 400 L0 400 Z"
          fill={MHFU_CARD.near}
        />
      </svg>
    );
  }

  if (isMh3(game)) {
    const p = desertPalette(accent, 'card');
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <circle cx="210" cy="110" r="34" fill={p.sun} opacity=".94" />
        {/* Far: wide, sweeping distant Great Desert sand-dune horizon tinted by the icon. */}
        <path
          d="M0 236 C48 214 96 206 148 224 C194 240 246 232 300 218 L300 400 L0 400 Z"
          fill={p.far}
          opacity=".92"
        />
        {/* Mid: broad, sweeping Great Desert dunes matching the hero banner's open, asymmetrical silhouette. */}
        <path
          d="M0 280 C16 272 32 266 48 266 C112 276 180 296 260 314 L300 322 L300 400 L0 400 Z"
          fill={p.mid}
        />
        <path
          d="M48 266 C112 276 180 296 260 314 L300 322 L300 400 L26 400 C38 348 38 302 48 266 Z"
          fill={p.midLit}
        />
        <path
          d="M16 400 C74 334 128 262 184 240 C224 250 264 264 300 274 L300 400 Z"
          fill={p.mid}
        />
        <path
          d="M184 240 C224 250 264 264 300 274 L300 400 L142 400 C172 342 168 286 184 240 Z"
          fill={p.midLit}
        />
        {/* Near: asymmetric deep desert-shadow foreground dune keeping the title crisp. */}
        <path
          d="M0 330 C66 320 132 344 198 338 C240 334 272 318 300 312 L300 400 L0 400 Z"
          fill={p.near}
        />
      </svg>
    );
  }

  if (isMh3u(game)) {
    const cardWave = 'M0 174 C55 162 110 182 165 170 C220 158 265 178 300 168';
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mh3u-card-water" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#35c9c2" />
            <stop offset="36%" stopColor="#146e82" />
            <stop offset="100%" stopColor="#062330" />
          </linearGradient>
          <clipPath id="mh3u-card-underwater">
            <path d={`${cardWave} L300 400 L0 400 Z`} />
          </clipPath>
        </defs>
        {/* Warm tropical sun sitting cleanly in the sky above the waterline. */}
        <circle cx="210" cy="110" r="34" fill="#ffe67a" />
        {/* Underwater body starting cleanly at the gently undulating waterline. */}
        <path d={`${cardWave} L300 400 L0 400 Z`} fill="url(#mh3u-card-water)" />
        {/* Underwater canyon walls, reef and bubbles strictly below the waterline. */}
        <g clipPath="url(#mh3u-card-underwater)">
          <path d="M0 228 C52 222 98 258 154 286 C206 302 254 240 300 222 L300 400 L0 400 Z" fill="#115c6e" opacity=".86" />
          <path d="M0 276 C54 260 104 286 156 298 C208 308 254 266 300 262 L300 400 L0 400 Z" fill="#0b4252" />
          <circle cx="152" cy="252" r="3.2" fill="#d8fff9" opacity=".34" />
          <circle cx="164" cy="224" r="2.1" fill="#d8fff9" opacity=".28" />
          <circle cx="148" cy="198" r="1.6" fill="#d8fff9" opacity=".22" />
          <circle cx="242" cy="232" r="2.6" fill="#d8fff9" opacity=".3" />
          <path d="M0 326 C74 310 148 334 224 322 C256 316 280 310 300 312 L300 400 L0 400 Z" fill="#051c26" />
        </g>
        {/* Crisp luminous surface ripple separating sky and sea. */}
        <path d={cardWave} fill="none" stroke="#c8fff8" strokeWidth="2" opacity=".52" />
      </svg>
    );
  }

  if (isMh3uWiiU(game)) {
    const p = tanziaPalette(accent, 'card');
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="tanzia-card-sea" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor={p.seaTop} />
            <stop offset="48%" stopColor={p.seaMid} />
            <stop offset="100%" stopColor={p.seaBot} />
          </linearGradient>
          <radialGradient id="tanzia-card-sheen" cx="50%" cy="0%" r="50%">
            <stop offset="0%" stopColor={p.sun} stopOpacity=".24" />
            <stop offset="60%" stopColor={p.sun} stopOpacity=".08" />
            <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
          </radialGradient>
          <linearGradient id="tanzia-card-beam-r" gradientUnits="userSpaceOnUse" x1="72" y1="212" x2="156" y2="236">
            <stop offset="0%" stopColor="#fff4c4" stopOpacity=".4" />
            <stop offset="52%" stopColor="#ffe89c" stopOpacity=".14" />
            <stop offset="100%" stopColor="#ffe89c" stopOpacity="0" />
          </linearGradient>
          <linearGradient id="tanzia-card-beam-l" gradientUnits="userSpaceOnUse" x1="72" y1="212" x2="26" y2="205">
            <stop offset="0%" stopColor="#fff4c4" stopOpacity=".24" />
            <stop offset="60%" stopColor="#ffe89c" stopOpacity=".08" />
            <stop offset="100%" stopColor="#ffe89c" stopOpacity="0" />
          </linearGradient>
          <radialGradient id="tanzia-card-lamp" cx="50%" cy="50%" r="50%">
            <stop offset="0%" stopColor="#fff7d1" stopOpacity=".95" />
            <stop offset="44%" stopColor="#ffe285" stopOpacity=".4" />
            <stop offset="100%" stopColor="#ffe285" stopOpacity="0" />
          </radialGradient>
          <filter id="tanzia-card-beam-blur" filterUnits="userSpaceOnUse" x="10" y="185" width="165" height="80">
            <feGaussianBlur stdDeviation="2.2" />
          </filter>
        </defs>
        <circle cx="210" cy="110" r="34" fill={p.sun} opacity=".94" />
        {/* Far: sweeping coastal headlands framing Port Tanzia's open ocean bay. */}
        <path d="M0 218 C36 212 72 224 106 254 L0 254 Z" fill={p.far} opacity=".88" />
        <path d="M210 254 C240 228 268 200 300 186 L300 254 Z" fill={p.far} opacity=".9" />
        {/* Mid: wide calm bay with compact distant Port Tanzia accents & prominent coastal headlands. */}
        <rect x="0" y="252" width="300" height="148" fill="url(#tanzia-card-sea)" />
        <rect x="130" y="252" width="160" height="56" fill="url(#tanzia-card-sheen)" />
        <g filter="url(#tanzia-card-beam-blur)">
          <polygon points="72,210 156,226 148,246 72,214" fill="url(#tanzia-card-beam-r)" />
          <polygon points="72,210 28,200 26,210 72,214" fill="url(#tanzia-card-beam-l)" />
        </g>
        {/* Distant slender sea-stack lighthouse accent. */}
        <path d="M58 268 L64 250 L67 234 L69 216 L75 215 L79 232 L81 248 L86 268 Z" fill={p.mid} />
        <path d="M70 210 L74 210 L75 216 L69 216 Z" fill="#fff2bd" opacity=".94" />
        <path d="M68 210 L72 206 L76 210 Z" fill={p.mid} />
        <circle cx="72" cy="212" r="9" fill="url(#tanzia-card-lamp)" />
        {/* Compact Port Tanzia cliffside quay & arched tusks accent on the distant right cliff. */}
        <path d="M286 220 C268 214 250 214 234 220 C250 220 268 222 287 228 Z" fill={p.mid} />
        <path d="M286 220 C268 214 250 214 234 220 C250 217 268 218 286 223 Z" fill="#e6f5dc" opacity=".3" />
        <path d="M284 236 C266 230 248 230 232 236 C248 236 266 238 285 244 Z" fill={p.mid} />
        <path d="M284 236 C266 230 248 230 232 236 C248 233 266 234 284 239 Z" fill="#e6f5dc" opacity=".28" />
        <path d="M282 252 C266 246 250 246 236 252 C250 252 266 254 283 259 Z" fill={p.mid} />
        <path d="M282 252 C266 246 250 246 236 252 C250 249 266 250 282 255 Z" fill="#e6f5dc" opacity=".24" />
        <path d="M226 278 L242 268 L260 268 L274 246 L286 216 L300 202 L300 284 L220 284 Z" fill={p.mid} />
        <circle cx="244" cy="266" r="4.2" fill="url(#tanzia-card-lamp)" opacity=".55" />
        <circle cx="244" cy="266" r="1.3" fill="#fff2bd" />
        <circle cx="264" cy="258" r="4.2" fill="url(#tanzia-card-lamp)" opacity=".48" />
        <circle cx="264" cy="258" r="1.3" fill="#fff2bd" />
        <rect x="64" y="272" width="16" height="2" rx="1" fill="#ffe89c" opacity=".26" />
        <rect x="236" y="288" width="14" height="2" rx="1" fill="#ffe89c" opacity=".24" />
        <rect x="184" y="260" width="46" height="2.6" rx="1.3" fill={p.sun} opacity=".28" />
        {/* Prominent natural coastal bluffs framing the foreground bay. */}
        <path d="M0 282 C42 284 82 296 120 314 L0 314 Z" fill={p.mid} />
        <path d="M216 314 C246 302 274 288 300 282 L300 314 Z" fill={p.mid} />
        {/* Near: broad sweeping coastal overlook foreground keeping the title sharp. */}
        <path d="M0 318 C72 308 148 336 226 322 C256 316 280 308 300 306 L300 400 L0 400 Z" fill={p.near} />
      </svg>
    );
  }

  if (isMh4u(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mh4u-card-far" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#286770" />
            <stop offset="68%" stopColor="#1b4b54" />
            <stop offset="100%" stopColor="#13363e" />
          </linearGradient>
          <linearGradient id="mh4u-card-cloud-gold" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#fff0c9" stopOpacity=".46" />
            <stop offset="54%" stopColor="#d4ebe4" stopOpacity=".18" />
            <stop offset="100%" stopColor="#153b45" stopOpacity="0" />
          </linearGradient>
          <linearGradient id="mh4u-card-cloud" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#e8f7f0" stopOpacity=".58" />
            <stop offset="56%" stopColor="#9cd1cc" stopOpacity=".24" />
            <stop offset="100%" stopColor="#153b45" stopOpacity="0" />
          </linearGradient>
          <filter id="mh4u-card-cloud-blur" filterUnits="userSpaceOnUse" x="-20" y="218" width="340" height="190">
            <feGaussianBlur stdDeviation="4.5" />
          </filter>
        </defs>
        <circle cx="210" cy="110" r="34" fill="#f7c548" />
        {/* Far: soaring Heaven's Mount spires framing a sky chasm with a suspended floating sky-rock monolith. */}
        <path
          d="M0 242 L38 206 L64 218 L98 142 L134 202 L164 360 L214 360 L274 162 L300 190 L300 400 L0 400 Z"
          fill="url(#mh4u-card-far)"
        />
        <path d="M98 142 L134 202 L120 200 L97 162 Z" fill="#f7c548" opacity=".18" />
        <path d="M274 162 L262 201.6 L270 200 L276 174 Z" fill="#f7c548" opacity=".18" />
        <path d="M158 184 L168 175 L184 174 L196 180 L198 188 L189 202 L180 218 L173 218 L167 202 L160 192 Z" fill="url(#mh4u-card-far)" />
        <path d="M158 184 L168 175 L174 188 L173 218 L167 202 L160 192 Z" fill="#13363e" opacity=".48" />
        <path d="M184 174 L196 180 L198 188 L189 202 L180 218 L183 202 L190 188 L188 181 Z" fill="#f7c548" opacity=".24" />
        <path d="M144 198 L151 195 L155 199 L151 206 L146 203 Z" fill="url(#mh4u-card-far)" opacity=".88" />
        <path d="M203 196 L209 194 L212 199 L208 205 L204 202 Z" fill="url(#mh4u-card-far)" opacity=".84" />
        {/* Mid: two-tier sun-kissed Sea of Clouds strictly behind solid stepped Sanctuary cliffs & ruined stone gate. */}
        <path
          filter="url(#mh4u-card-cloud-blur)"
          d="M-10 248 C48 232 104 244 160 250 C214 256 260 234 310 242 L310 360 L-10 360 Z"
          fill="url(#mh4u-card-cloud-gold)"
        />
        <path
          filter="url(#mh4u-card-cloud-blur)"
          d="M-10 264 C52 248 106 258 158 268 C210 278 256 254 310 260 L310 400 L-10 400 Z"
          fill="url(#mh4u-card-cloud)"
        />
        <path d="M0 260 L54 258 L92 278 L142 328 L174 400 L0 400 Z" fill="#143943" />
        <path d="M164 400 L188 328 L216 268 L278 268 L300 272 L300 400 Z" fill="#143943" />
        {/* Ancient ruined Sanctuary stone gateway & broken monolith perched on the right cliff plateau. */}
        <path d="M222 270 L225 265 L273 265 L276 270 Z" fill="#143943" />
        <path d="M228 266 L230 239 L236 239 L237 266 Z" fill="#143943" />
        <path d="M225 239 L226 235 L243 235 L241 239 Z" fill="#143943" />
        <path d="M228 235 L229 232 L238 232 L239 235 Z" fill="#143943" />
        <path d="M258 266 L259 236 L265 236 L267 266 Z" fill="#143943" />
        <path d="M251 236 L253 232 L269 232 L270 236 Z" fill="#143943" />
        <path d="M256 232 L257 229 L266 229 L267 232 Z" fill="#143943" />
        <path d="M244 266 L245.5 254 L249 252 L252 256 L252.5 266 Z" fill="#143943" />
        <path d="M226 235 L243 235 L242 237 L225.5 237 Z" fill="#f7c548" opacity=".24" />
        <path d="M234.2 239 L236 239 L237 265 L235.2 265 Z" fill="#f7c548" opacity=".22" />
        <path d="M257 229 L266 229 L266.5 230.6 L256.5 230.6 Z" fill="#f7c548" opacity=".24" />
        <path d="M253 232 L269 232 L269.5 234 L252 234 Z" fill="#f7c548" opacity=".24" />
        <path d="M259 236 L260.8 236 L259.8 265 L258 265 Z" fill="#f7c548" opacity=".22" />
        <path d="M245.5 254 L249 252 L249 254 L246.8 255.3 L245.5 265 L244.2 265 Z" fill="#f7c548" opacity=".2" />
        {/* Near: crisp stepped Sanctuary cliff rim keeping the title sharp. */}
        <path d="M0 322 L76 312 L152 332 L236 314 L300 320 L300 400 L0 400 Z" fill="#09191f" />
      </svg>
    );
  }

  if (isMhgu(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mhgu-card-comet-glow" gradientUnits="userSpaceOnUse" x1="68" y1="156" x2="156" y2="118">
            <stop offset="0%" stopColor="#ff3b5c" stopOpacity="0" />
            <stop offset="58%" stopColor="#ff4769" stopOpacity=".44" />
            <stop offset="100%" stopColor="#ff94a2" stopOpacity=".74" />
          </linearGradient>
          <linearGradient id="mhgu-card-comet" gradientUnits="userSpaceOnUse" x1="68" y1="156" x2="156" y2="118">
            <stop offset="0%" stopColor="#ff4769" stopOpacity="0" />
            <stop offset="62%" stopColor="#ff6b7d" stopOpacity=".74" />
            <stop offset="100%" stopColor="#fff2f4" stopOpacity=".98" />
          </linearGradient>
          <radialGradient id="mhgu-card-comet-head" cx="50%" cy="50%" r="50%">
            <stop offset="0%" stopColor="#fff5f7" stopOpacity=".95" />
            <stop offset="42%" stopColor="#ff5c72" stopOpacity=".52" />
            <stop offset="100%" stopColor="#ff3b5c" stopOpacity="0" />
          </radialGradient>
          <filter id="mhgu-card-comet-blur" filterUnits="userSpaceOnUse" x="48" y="96" width="130" height="82">
            <feGaussianBlur stdDeviation="2.5" />
          </filter>
        </defs>
        <circle cx="210" cy="110" r="34" fill="#ffd9b0" opacity=".95" />
        {/* Subtle crimson Valstrax comet streak clear of the top-left icon and right-side sun. */}
        <line x1="68" y1="156" x2="156" y2="118" stroke="url(#mhgu-card-comet-glow)" strokeWidth="5.5" strokeLinecap="round" filter="url(#mhgu-card-comet-blur)" />
        <polygon points="68,156 155.4,116.7 156.6,119.3" fill="url(#mhgu-card-comet)" />
        <circle cx="156" cy="118" r="5.5" fill="url(#mhgu-card-comet-head)" />
        <circle cx="156" cy="118" r="1.6" fill="#fff5f7" opacity=".95" />
        {/* Far: Ruined Pinnacle highland peaks framing a twilight saddle. */}
        <path
          d="M0 228 L34 208 L64 182 L88 180 L128 228 L168 244 L216 234 L262 184 L300 212 L300 400 L0 400 Z"
          fill="#662140"
          opacity=".92"
        />
        <path d="M88 180 L128 228 L114 226 L84 192 Z" fill="#ff9c80" opacity=".2" />
        <path d="M262 184 L216 234 L228 232 L264 196 Z" fill="#ff9c80" opacity=".22" />
        {/* Mid: layered Ruined Pinnacle cliff ridges stepping into deep twilight plum. */}
        <path
          d="M0 264 L54 246 L112 272 L176 294 L244 282 L300 268 L300 400 L0 400 Z"
          fill="#4d1838"
        />
        <path
          d="M52 400 L118 338 L178 296 L236 254 L274 260 L300 248 L300 400 Z"
          fill="#2d0d24"
        />
        <path d="M236 254 L178 296 L190 296 L239 264 Z" fill="#ff9c80" opacity=".14" />
        {/* Near: crisp obsidian-plum summit cliff keeping the title sharp. */}
        <path d="M0 326 L68 318 L138 336 L216 328 L272 312 L300 316 L300 400 L0 400 Z" fill="#140718" />
      </svg>
    );
  }

  if (isMh1(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mh1-card-far" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="#612419" />
            <stop offset="52%" stopColor="#3d150e" />
            <stop offset="100%" stopColor="#260d09" />
          </linearGradient>
        </defs>
        <circle cx="210" cy="110" r="34" fill={MH1_CARD.sun} opacity=".95" />
        {/* Far: the launcher's original mountain silhouette with exact-edge sunlit sunset facets. */}
        <path
          d="M0 270 L60 200 L110 245 L170 160 L230 240 L300 190 L300 400 L0 400 Z"
          fill="url(#mh1-card-far)"
        />
        <path d="M60 200 L100 236 L86 235 L60 214 Z" fill="#ffbe73" opacity=".16" />
        <path d="M170 160 L221 228 L204 226 L170 180 Z" fill="#ffc47a" opacity=".22" />
        <path d="M300 190 L244 230 L258 229 L300 206 Z" fill="#ffbe73" opacity=".18" />
        {/* Near: original dark foreground ridge keeping the title sharp. */}
        <path
          d="M0 330 L70 290 L140 320 L210 285 L300 320 L300 400 L0 400 Z"
          fill={MH1_CARD.near}
        />
      </svg>
    );
  }

  const p = paletteFromAccent(accent, 'card');
  if (isPortable3rd(game)) {
    return (
      <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
        <defs>
          <linearGradient id="mhp3-card-mist" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor={p.sun} stopOpacity=".32" />
            <stop offset="58%" stopColor={p.sun} stopOpacity=".11" />
            <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
          </linearGradient>
          <filter id="mhp3-card-mist-blur" filterUnits="userSpaceOnUse" x="-15" y="185" width="330" height="110">
            <feGaussianBlur stdDeviation="6" />
          </filter>
          <linearGradient id="mhp3-card-stream" x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor={p.far} />
            <stop offset="54%" stopColor={p.mid} />
            <stop offset="100%" stopColor={p.near} />
          </linearGradient>
          <radialGradient id="mhp3-card-sheen" cx="50%" cy="0%" r="50%">
            <stop offset="0%" stopColor={p.sun} stopOpacity=".22" />
            <stop offset="60%" stopColor={p.sun} stopOpacity=".06" />
            <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
          </radialGradient>
        </defs>
        <circle cx="210" cy="110" r="34" fill={p.sun} opacity=".9" />
        {/* Far: clean Misty Peaks karst domes veiled at their base in soft drifting mountain mist. */}
        <path
          d="M0 264 C24 252 44 166 84 162 C124 158 144 242 178 256 C210 268 232 192 266 190 C284 189 294 212 300 232 L300 400 L0 400 Z"
          fill={p.far}
          opacity=".88"
        />
        <path
          filter="url(#mhp3-card-mist-blur)"
          d="M-10 242 C58 228 128 246 198 234 C248 226 280 232 310 238 L310 305 L-10 305 Z"
          fill="url(#mhp3-card-mist)"
        />
        {/* Mid: serene mountain stream, hilltop Yukumo torii gate & arched Area-3 wooden bridge. */}
        <rect x="0" y="278" width="300" height="122" fill="url(#mhp3-card-stream)" />
        <rect x="130" y="278" width="160" height="48" fill="url(#mhp3-card-sheen)" />
        <path d="M68 260 L70 237 L73 237 L72 260 Z" fill={p.mid} />
        <path d="M82 260 L81 237 L84 237 L86 260 Z" fill={p.mid} />
        <path d="M64 241 L90 241 L89 243.5 L65 243.5 Z" fill={p.mid} />
        <path d="M75.8 236 L78.2 236 L78.2 241 L75.8 241 Z" fill={p.mid} />
        <path d="M60 233.5 C70 237 84 237 94 233.5 L92.5 237.5 C83 239.5 71 239.5 61.5 237.5 Z" fill={p.mid} />
        <path d="M0 264 C26 254 52 256 76 256 C104 256 122 276 140 294 L0 294 Z" fill={p.mid} />
        <path d="M212 294 C236 274 268 258 300 260 L300 294 Z" fill={p.mid} />
        <path d="M126 290 Q175 273 224 290 L224 294 Q175 278 126 294 Z" fill={p.mid} />
        <path d="M130 285.5 Q175 268.5 220 285.5" fill="none" stroke={p.mid} strokeWidth="1.6" strokeLinecap="round" />
        <rect x="143" y="282" width="1.6" height="6.5" fill={p.mid} />
        <rect x="159" y="278" width="1.6" height="6.5" fill={p.mid} />
        <rect x="174.2" y="276.5" width="1.6" height="6.5" fill={p.mid} />
        <rect x="189.4" y="278" width="1.6" height="6.5" fill={p.mid} />
        <rect x="205.4" y="282" width="1.6" height="6.5" fill={p.mid} />
        <rect x="153" y="284" width="2" height="14" fill={p.mid} />
        <rect x="195" y="284" width="2" height="14" fill={p.mid} />
        <rect x="156" y="300" width="38" height="2.2" rx="1.1" fill={p.sun} opacity=".22" />
        <rect x="165" y="307" width="20" height="1.8" rx="0.9" fill={p.sun} opacity=".14" />
        {/* Near: calm rounded foreground hills keeping the title sharp. */}
        <path
          d="M0 322 C54 300 108 304 162 324 C212 342 256 306 300 314 L300 400 L0 400 Z"
          fill={p.near}
        />
      </svg>
    );
  }
  return (
    <svg viewBox="0 0 300 400" preserveAspectRatio="xMidYMax slice" aria-hidden="true" style={{ position: 'absolute', inset: 0, width: '100%', height: '100%' }}>
      <circle cx="210" cy="110" r="34" fill={p.sun} opacity=".85" />
      <path d="M0 270 L60 200 L110 245 L170 160 L230 240 L300 190 L300 400 L0 400 Z" fill={p.far} />
      <path d="M0 330 L70 290 L140 320 L210 285 L300 320 L300 400 L0 400 Z" fill={p.near} />
    </svg>
  );
}
