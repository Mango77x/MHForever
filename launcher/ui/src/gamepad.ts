// Gamepad and arrow-key navigation: the whole launcher can be used without a mouse (docs/07-launcher-ux.md §1).
//
// D-pad / left stick (or arrow keys) move the focus spatially between controls, A activates, B goes back, Y opens the focused card's menu. Range inputs
// take left/right as value changes. Navigation is confined to the topmost open layer (an element with
// `data-nav-scope`), so menus, drawers and dialogs trap the focus like a console UI.

type Dir = 'up' | 'down' | 'left' | 'right';

const FOCUSABLE = 'button:not(:disabled):not([data-nav-skip]), input:not(:disabled), [tabindex]:not([tabindex="-1"])';

function scopeRoot(): ParentNode {
  const scopes = Array.from(document.querySelectorAll<HTMLElement>('[data-nav-scope]'));
  return scopes.length > 0 ? scopes[scopes.length - 1] : document;
}

function visible(el: HTMLElement): boolean {
  const r = el.getBoundingClientRect();
  if (r.width === 0 || r.height === 0) return false;
  const style = getComputedStyle(el);
  return style.visibility !== 'hidden' && style.pointerEvents !== 'none';
}

function focusEl(el: HTMLElement) {
  (el as HTMLElement & { focus(o?: { focusVisible?: boolean; preventScroll?: boolean }): void }).focus({ focusVisible: true });
  el.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
}

export function move(dir: Dir) {
  const root = scopeRoot();
  const items = Array.from(root.querySelectorAll<HTMLElement>(FOCUSABLE)).filter(visible);
  if (items.length === 0) return;
  const current = document.activeElement as HTMLElement | null;
  if (!current || !items.includes(current)) {
    focusEl(items.find((i) => i.dataset.navDefault !== undefined) ?? items[0]);
    return;
  }
  if (current instanceof HTMLInputElement && current.type === 'range' && (dir === 'left' || dir === 'right')) {
    // Use each camera setting's own increment. Volume sliders omit step and move by five.
    const step = Number(current.step || 5);
    const next = Math.min(Number(current.max), Math.max(Number(current.min), Number(current.value) + (dir === 'right' ? step : -step)));
    const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value')?.set;
    setter?.call(current, String(next));
    current.dispatchEvent(new Event('input', { bubbles: true }));
    current.dispatchEvent(new Event('change', { bubbles: true }));
    return;
  }
  const a = current.getBoundingClientRect();
  const ax = a.left + a.width / 2, ay = a.top + a.height / 2;
  let best: HTMLElement | null = null;
  let bestScore = Infinity;
  for (const el of items) {
    if (el === current) continue;
    const b = el.getBoundingClientRect();
    const bx = b.left + b.width / 2, by = b.top + b.height / 2;
    const dx = bx - ax, dy = by - ay;
    let primary: number, cross: number;
    if (dir === 'right') { primary = dx; cross = Math.abs(dy); }
    else if (dir === 'left') { primary = -dx; cross = Math.abs(dy); }
    else if (dir === 'down') { primary = dy; cross = Math.abs(dx); }
    else { primary = -dy; cross = Math.abs(dx); }
    if (primary <= 4) continue;
    const score = primary + cross * 2.2;
    if (score < bestScore) { bestScore = score; best = el; }
  }
  if (best) focusEl(best);
}

// A menu open over the page: B and Escape close it and nothing else.
let closeMenu: (() => void) | null = null;
export function setOpenMenu(close: (() => void) | null) { closeMenu = close; }

export function back() {
  if (closeMenu) { closeMenu(); return; }
  window.dispatchEvent(new CustomEvent('mhf-back'));
}

function activate() {
  const el = document.activeElement as HTMLElement | null;
  if (el && el !== document.body && scopeRoot().contains(el)) el.click();
  else move('down');
}

// Y: what a right click on the focused element does.
function openMenu() {
  const el = document.activeElement as HTMLElement | null;
  if (!el || el === document.body || !scopeRoot().contains(el)) return;
  const r = el.getBoundingClientRect();
  el.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: r.left + r.width / 2, clientY: r.top + r.height / 3 }));
}

let started = false;
let paused = false;
let padUsedCallback: ((used: boolean) => void) | null = null;

// The crop dialog uses this to show the pad hints only after the controller is actually used.
export function markPadUsed(used: boolean) {
  padUsedCallback?.(used);
}

// While the player is recording a key in Settings, neither the keyboard nor a pad may move the focus around.
export function setNavigationPaused(value: boolean) {
  paused = value;
}

// A pad is read whatever window the player is in, unlike the keyboard: while they play, it must only reach the game. So
// the launcher leaves the pad alone from when a game opens until it closes or the player comes back to this window, and
// while they are in any other window. Told by events: document.hasFocus() can say yes with another window in front.
let away = false;

export function setGameOpen(value: boolean) {
  away = value;
}

export function startNavigation(onPadUsed: (used: boolean) => void) {
  if (started) return;
  started = true;
  // The browser does not count a pad as a keyboard: once the player has touched or clicked, :focus-visible stays off and
  // what the pad chose would not show. styles.css shows it by this.
  const report = onPadUsed;
  onPadUsed = (used) => {
    document.documentElement.toggleAttribute('data-pad', used);
    report(used);
  };
  padUsedCallback = onPadUsed;

  window.addEventListener('keydown', (e) => {
    if (paused) return;
    const target = e.target as HTMLElement;
    const typing = target instanceof HTMLInputElement &&
      (target.type === 'text' || target.type === 'password' || target.type === 'search' || target.type === 'email' || target.type === 'url');
    const map: Record<string, Dir> = { ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right' };
    if (e.key === 'Escape') { back(); return; }
    if (typing || !(e.key in map)) return;
    if (target instanceof HTMLInputElement && target.type === 'range' && (e.key === 'ArrowLeft' || e.key === 'ArrowRight')) return;
    e.preventDefault();
    move(map[e.key]);
  });
  window.addEventListener('mousemove', () => onPadUsed(false), { passive: true });
  window.addEventListener('blur', () => { away = true; });
  for (const here of ['focus', 'pointerdown', 'keydown']) window.addEventListener(here, () => { away = false; }, true);

  // Edge-triggered buttons with key repeat for directions (first repeat after 380 ms, then every 110 ms).
  const held = new Map<string, number>();
  // A button pressed while the pad is not the launcher's (or while a key is recorded) does nothing here until let go: the
  // press that quits the game must not choose something in the launcher that comes back.
  let ours = false;
  let last = 0;
  const press = (key: string, pressed: boolean, now: number, action: () => void, repeat: boolean) => {
    if (!pressed) { held.delete(key); return; }
    if (!ours) { held.set(key, Infinity); return; }
    const since = held.get(key);
    if (since === undefined) { held.set(key, now); action(); onPadUsed(true); return; }
    if (repeat && now - since > 380) { held.set(key, now - 380 + 110); action(); }
  };
  const loop = (now: number) => {
    ours = !paused && !away && now - last < 250; // a hidden window gets no frames: the first one only looks
    last = now;
    const pads = navigator.getGamepads ? navigator.getGamepads() : [];
    for (const pad of pads) {
      if (!pad || !pad.connected) continue;
      const b = (i: number) => !!pad.buttons[i]?.pressed;
      const ax = pad.axes[0] ?? 0, ay = pad.axes[1] ?? 0;
      press(pad.index + 'up', b(12) || ay < -0.55, now, () => move('up'), true);
      press(pad.index + 'down', b(13) || ay > 0.55, now, () => move('down'), true);
      press(pad.index + 'left', b(14) || ax < -0.55, now, () => move('left'), true);
      press(pad.index + 'right', b(15) || ax > 0.55, now, () => move('right'), true);
      press(pad.index + 'a', b(0), now, activate, false);
      press(pad.index + 'b', b(1), now, back, false);
      press(pad.index + 'y', b(3), now, openMenu, false);
    }
    requestAnimationFrame(loop);
  };
  requestAnimationFrame(loop);
}
