import { useEffect, useState, type CSSProperties } from 'react';
import type { Game } from './bridge';

// The launcher ships no art from the series (docs/07-launcher-ux.md §1): every scene below is original,
// abstract scenery in the launcher's flat, layered style with the sun/moon in the same position. Freedom gets
// a deep royal-blue night coast, Freedom 2 bright glacier peaks, Freedom Unite a green forest valley and lake,
// Portable 3rd rounded misty karst peaks, and any other game a mountain range whose palette follows its icon.

type Parallax = (depth: number, scale: number) => CSSProperties;

type Palette = { sky: string; far: string; mid: string; near: string; sun: string; border: string };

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
  return `hsla(${Math.round(h)}, ${Math.round(s)}%, ${Math.round(l)}%, ${a})`;
}

function accentBorder(accent?: string): string {
  const rgb = rgbOf(accent);
  if (!rgb) return MHFU_HERO.border;
  const [h, s] = rgbToHsl(...rgb);
  return hsl(h, Math.max(35, Math.min(75, s * 100)), 65, 0.6);
}

function paletteFromAccent(accent: string | undefined, kind: 'hero' | 'card'): Palette {
  const rgb = rgbOf(accent);
  const [h, rawS] = rgb ? rgbToHsl(...rgb) : [135, 0.35];
  const s = Math.max(0.3, Math.min(0.7, rawS));
  const sky = kind === 'hero'
    ? `linear-gradient(180deg, ${hsl(h, s * 55, 8)} 0%, ${hsl(h, s * 60, 18)} 45%, ${hsl(h, s * 65, 58)} 100%)`
    : `linear-gradient(180deg, ${hsl(h, s * 55, 8)}, ${hsl(h, s * 60, 28)} 60%, ${hsl(h, s * 65, 62)})`;
  return {
    sky,
    far: hsl(h, s * 55, 36),
    mid: hsl(h, s * 60, 22),
    near: hsl(h, s * 65, 10),
    sun: hsl((h + 35) % 360, 60, 82),
    border: accentBorder(accent),
  };
}

// A game's own accent: the uploaded picture when there is one, otherwise the icon of a game we have no palette for.
// Freedom and Freedom Unite keep their tuned palettes, so their icons do not override them.
export function gameAccent(game: Game | undefined, imageAccent?: string, iconAccent?: string): string | undefined {
  if (imageAccent) return imageAccent;
  if (!game || isFreedom(game) || isFreedom2(game) || isFreedomUnite(game)) return undefined;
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
  if (isFreedom(game)) return FREEDOM_SKY;
  if (isFreedom2(game)) return MHF2_HERO_SKY;
  if (isFreedomUnite(game)) return MHFU_HERO_SKY;
  return paletteFromAccent(accent, 'hero').sky;
}

export function cardSky(game: Game, accent?: string): string {
  if (isFreedom(game)) return FREEDOM_SKY;
  if (isFreedom2(game)) return MHF2_CARD_SKY;
  if (isFreedomUnite(game)) return MHFU_CARD_SKY;
  return paletteFromAccent(accent, 'card').sky;
}

export function cardBorderColor(game: Game, accent?: string): string {
  if (accent) return accentBorder(accent);
  if (isFreedom(game)) return 'rgba(88, 148, 232, 0.68)';
  if (isFreedom2(game)) return MHF2_BORDER;
  if (isFreedomUnite(game)) return MHFU_HERO.border;
  return accentBorder(undefined);
}

/** The wide banner's edge follows its picture, or its own drawn palette when there is none. */
export function heroBorderColor(game: Game | undefined, accent?: string): string | undefined {
  return game ? cardBorderColor(game, accent) : undefined;
}

/** The wide scene behind the game's name on Home. */
export function HeroScenery({ game, layer, accent }: { game?: Game; layer: Parallax; accent?: string }) {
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
        {/* Far: wide Great Forest highland valley sloping gently toward the sunlit basin, with the sun in the same spot. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhfu-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={MHFU_HERO.sun} stopOpacity=".28" />
              <stop offset="55%" stopColor={MHFU_HERO.sun} stopOpacity=".08" />
              <stop offset="100%" stopColor={MHFU_HERO.sun} stopOpacity="0" />
            </radialGradient>
          </defs>
          <circle cx="880" cy="166" r="155" fill="url(#mhfu-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={MHFU_HERO.sun} opacity=".94" />
          <path
            d="M0 218 C110 236 225 272 365 304 C470 326 565 288 665 284 C765 280 865 316 965 292 C1048 272 1124 238 1200 248 L1200 500 L0 500 Z"
            fill={MHFU_HERO.far}
          />
        </svg>
        {/* Middle: calm Great Forest lake in the valley floor with a small mossy islet, framed by sweeping green slopes. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mhfu-hero-lake" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#357d50" />
              <stop offset="100%" stopColor="#143b24" />
            </linearGradient>
          </defs>
          <rect x="0" y="342" width="1200" height="158" fill="url(#mhfu-hero-lake)" />
          {/* Left and right forested valley banks sloping into the lake. */}
          <path
            d="M0 296 C115 304 240 328 380 356 C432 366 472 372 510 374 L0 374 Z"
            fill={MHFU_HERO.mid}
          />
          <path
            d="M735 374 C815 366 905 330 1005 306 C1078 288 1144 294 1200 310 L1200 374 Z"
            fill={MHFU_HERO.mid}
          />
          {/* Small calm mossy island in the lake, as in Great Forest. */}
          <path
            d="M556 352 C576 334 612 332 642 342 C656 346 668 352 676 358 L544 358 Z"
            fill={MHFU_HERO.mid}
          />
          <path
            d="M0 372 L1200 372 L1200 500 L0 500 Z"
            fill={MHFU_HERO.mid}
            opacity=".65"
          />
        </svg>
        {/* Near: calm dark emerald meadow foreground framing the bottom cleanly. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 402 C195 418 415 438 640 432 C845 426 1025 404 1200 396 L1200 500 L0 500 Z"
            fill={MHFU_HERO.near}
          />
        </svg>
      </>
    );
  }

  const p = paletteFromAccent(accent, 'hero');
  if (isPortable3rd(game)) {
    return (
      <>
        {/* Far: tall, rounded Misty Peaks karst domes rising out of soft mist, with the sun in the same spot. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(12, 1.04)}>
          <defs>
            <radialGradient id="mhp3-hero-glow" cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor={p.sun} stopOpacity=".26" />
              <stop offset="55%" stopColor={p.sun} stopOpacity=".08" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </radialGradient>
            <linearGradient id="mhp3-hero-mist" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.sun} stopOpacity="0" />
              <stop offset="55%" stopColor={p.sun} stopOpacity=".16" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </linearGradient>
          </defs>
          <circle cx="880" cy="166" r="155" fill="url(#mhp3-hero-glow)" />
          <circle cx="880" cy="166" r="62" fill={p.sun} opacity=".92" />
          <path
            d="M0 350 C45 342 85 268 145 190 C185 138 238 142 272 204 C308 268 338 308 380 300 C422 292 446 150 502 142 C558 134 584 252 636 286 C684 316 728 242 786 248 C840 254 888 326 948 318 C1004 310 1028 166 1084 162 C1136 158 1166 250 1200 282 L1200 500 L0 500 Z"
            fill={p.far}
            opacity=".88"
          />
          <rect x="0" y="255" width="1200" height="170" fill="url(#mhp3-hero-mist)" />
        </svg>
        {/* Middle: smooth, sweeping rounded ridges with a faint mist layer at the base. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(26, 1.06)}>
          <defs>
            <linearGradient id="mhp3-hero-mist-mid" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor={p.sun} stopOpacity="0" />
              <stop offset="60%" stopColor={p.sun} stopOpacity=".1" />
              <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
            </linearGradient>
          </defs>
          <path
            d="M0 374 C85 322 175 290 272 302 C362 313 424 366 518 364 C612 362 688 298 784 300 C876 302 942 362 1036 346 C1106 334 1158 318 1200 330 L1200 500 L0 500 Z"
            fill={p.mid}
          />
          <rect x="0" y="340" width="1200" height="120" fill="url(#mhp3-hero-mist-mid)" />
        </svg>
        {/* Near: calm, rounded foreground hills. */}
        <svg className="layer" viewBox="0 0 1200 500" preserveAspectRatio="xMidYMid slice" aria-hidden="true" style={layer(44, 1.08)}>
          <path
            d="M0 434 C110 402 215 406 325 428 C435 450 540 402 660 408 C775 414 865 446 985 426 C1068 412 1138 402 1200 416 L1200 500 L0 500 Z"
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
            <stop offset="0%" stopColor="#357d50" />
            <stop offset="100%" stopColor="#143b24" />
          </linearGradient>
        </defs>
        <circle cx="210" cy="110" r="34" fill={MHFU_CARD.sun} opacity=".94" />
        {/* Far: slim distant Great Forest highland ridge clearly framing the valley behind the lake. */}
        <path
          d="M0 208 C52 218 100 238 152 250 C194 260 242 234 300 220 L300 400 L0 400 Z"
          fill={MHFU_CARD.far}
        />
        {/* Mid: calm forest lake with a small mossy islet, framed by sloping green valley banks. */}
        <rect x="0" y="266" width="300" height="134" fill="url(#mhfu-card-lake)" />
        <path d="M0 242 C38 248 76 266 116 286 L0 286 Z" fill={MHFU_CARD.mid} />
        <path d="M204 286 C238 274 268 256 300 248 L300 286 Z" fill={MHFU_CARD.mid} />
        <path d="M138 278 C150 266 170 266 184 274 C190 277 194 280 198 282 L132 282 Z" fill={MHFU_CARD.mid} />
        {/* Near: calm dark emerald meadow foreground. */}
        <path
          d="M0 320 C76 314 152 332 228 322 C258 318 282 314 300 310 L300 400 L0 400 Z"
          fill={MHFU_CARD.near}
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
            <stop offset="0%" stopColor={p.sun} stopOpacity="0" />
            <stop offset="55%" stopColor={p.sun} stopOpacity=".16" />
            <stop offset="100%" stopColor={p.sun} stopOpacity="0" />
          </linearGradient>
        </defs>
        <circle cx="210" cy="110" r="34" fill={p.sun} opacity=".85" />
        <path
          d="M0 264 C24 252 44 166 84 162 C124 158 144 242 178 256 C210 268 232 192 266 190 C284 189 294 212 300 232 L300 400 L0 400 Z"
          fill={p.far}
        />
        <rect x="0" y="250" width="300" height="92" fill="url(#mhp3-card-mist)" />
        <path
          d="M0 322 C48 296 98 298 152 320 C204 340 250 302 300 314 L300 400 L0 400 Z"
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
