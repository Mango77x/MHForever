import { useEffect, useLayoutEffect, useMemo, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import type { WikiData, WikiText } from './bridge';
import { setOpenMenu } from './gamepad';
import { FullscreenIcon } from './icons';
import { weaponClassName } from './wikiGames';

// One weapon class's upgrade trees on an open canvas: a column per upgrade step, the weapon a tree starts from on the
// left, each weapon joined to the ones it upgrades into. A line goes on to the right as long as it can; a weapon that
// branches puts its other upgrades on the rows below. Each icon is the game's, in the weapon's rarity colour.
//
// Cross-class links are shown as faded "ghost" weapons: one on the left where a tree starts from a weapon of another
// class, one on the right where a weapon upgrades into another class. A weapon two weapons of this class upgrade into
// is placed once; its second parent gets a dashed line to it (cycles end the same way).
//
// On the page the canvas goes down to the bottom of the window. Full screen, it covers the whole launcher window, with
// `bar` above it; B and Escape leave it.

export type Weapon = NonNullable<WikiData['weapons']>[number];
type Sheet = { size: number; columns: number; count: number; sheet: string };

const NODE_W = 214, NODE_H = 36, COL = 262, ROW = 46, TREE_GAP = 22, PAD = 28, TOP = 54; // TOP: clear of the button and the counter in the corner

type Node = { key: string; w: Weapon; col: number; row: number; tree: number; ghost?: 'from' | 'into' };
type Edge = { from: string; to: string; extra?: boolean };

function layout(all: Weapon[], cls: number) {
  const byId = new Map(all.map((w) => [`${w.kind}:${w.id}`, w]));
  const get = (w: Weapon, id: number) => byId.get(`${w.kind}:${id}`);
  const parents = (w: Weapon) => (w.upgradeFrom ?? []).map((p) => get(w, p)).filter((p): p is Weapon => p !== undefined);
  const mine = all.filter((w) => w.class === cls);
  const roots = mine.filter((w) => !parents(w).some((p) => p.class === cls)).sort((a, b) => a.rarity - b.rarity || a.id - b.id);
  const nodes: Node[] = [];
  const edges: Edge[] = [];
  const shown = new Set<string>();
  const primary = new Map<string, string>(); // weapon -> the parent it is placed under
  let next = 0, tree = 0;

  const place = (w: Weapon, col: number): number => {
    shown.add(w.uid);
    const node: Node = { key: w.uid, w, col, row: -1, tree };
    nodes.push(node);
    for (const id of w.upgradeInto ?? []) {
      const c = get(w, id);
      if (!c) continue;
      let row: number;
      if (c.class !== cls) {
        const key = `${w.uid}>${c.uid}`;
        row = next++;
        nodes.push({ key, w: c, col: col + 1, row, tree, ghost: 'into' });
        edges.push({ from: w.uid, to: key });
      } else if (shown.has(c.uid)) {
        edges.push({ from: w.uid, to: c.uid, extra: true });
        continue;
      } else {
        primary.set(c.uid, w.uid);
        row = place(c, col + 1);
        edges.push({ from: w.uid, to: c.uid });
      }
      if (node.row < 0) node.row = row;
    }
    if (node.row < 0) node.row = next++;
    return node.row;
  };
  const start = (w: Weapon) => {
    const outside = parents(w).filter((p) => p.class !== cls);
    const row = place(w, outside.length ? 1 : 0);
    outside.forEach((p, n) => {
      const key = `${p.uid}>${w.uid}`;
      nodes.push({ key, w: p, col: 0, row: n === 0 ? row : next++, tree, ghost: 'from' });
      edges.push({ from: key, to: w.uid });
    });
    tree += 1;
  };
  for (const r of roots) if (!shown.has(r.uid)) start(r);
  for (const w of mine) if (!shown.has(w.uid)) start(w); // a loop no root leads to
  const at = new Map(nodes.map((n) => [n.key, { x: PAD + n.col * COL, y: TOP + n.row * ROW + n.tree * TREE_GAP }]));
  const width = PAD * 2 + Math.max(0, ...nodes.map((n) => n.col)) * COL + NODE_W;
  const height = TOP + PAD + Math.max(0, ...nodes.map((n) => n.row)) * ROW + Math.max(0, tree - 1) * TREE_GAP + NODE_H;
  return { nodes, edges, at, primary, width, height };
}

// A square of an icon sheet the extraction drew, at `scale` times its size.
export function SheetIcon({ icons, sprite, scale = 1, style }: { icons?: Sheet; sprite?: number; scale?: number; style?: CSSProperties }) {
  if (!icons || sprite === undefined || sprite < 0 || sprite >= icons.count) return null;
  const s = Math.round(icons.size * scale); // whole pixels: a part of one shows the next icon's edge
  const x = (sprite % icons.columns) * s, y = Math.floor(sprite / icons.columns) * s;
  const rows = Math.ceil(icons.count / icons.columns);
  return (
    <span aria-hidden style={{
      display: 'inline-block', flex: 'none', width: s, height: s, verticalAlign: 'middle',
      backgroundImage: `url(${icons.sheet})`, backgroundPosition: `-${x}px -${y}px`, backgroundRepeat: 'no-repeat',
      backgroundSize: `${icons.columns * s}px ${rows * s}px`, imageRendering: 'pixelated', ...style,
    }} />
  );
}

// An elbow from the right of one weapon to the left of the next, rounded at its corners; a dashed curve for a second
// parent.
function path(a: { x: number; y: number }, b: { x: number; y: number }, extra?: boolean) {
  const x1 = a.x + NODE_W, y1 = a.y + NODE_H / 2, x2 = b.x, y2 = b.y + NODE_H / 2;
  if (extra) {
    const bend = Math.max(60, Math.abs(x2 - x1) / 2);
    return `M ${x1} ${y1} C ${x1 + bend} ${y1}, ${x2 - bend} ${y2}, ${x2} ${y2}`;
  }
  if (y1 === y2) return `M ${x1} ${y1} H ${x2}`;
  const xm = x1 + (COL - NODE_W) / 2, r = Math.min(8, Math.abs(y2 - y1) / 2), d = Math.sign(y2 - y1);
  return `M ${x1} ${y1} H ${xm - r} Q ${xm} ${y1} ${xm} ${y1 + d * r} V ${y2 - d * r} Q ${xm} ${y2} ${xm + r} ${y2} H ${x2}`;
}

export function WeaponTree({ wiki, cls, lang, query, selected, onSelect, aside, bar, full, onFull }: {
  wiki: WikiData; cls: number; lang: string; query: string; selected?: string;
  onSelect: (w: Weapon) => void; aside?: ReactNode; bar?: ReactNode; full: boolean; onFull: (full: boolean) => void;
}) {
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const { nodes, edges, at, primary, width, height } = useMemo(() => layout(wiki.weapons ?? [], cls), [wiki, cls]);
  const root = useRef<HTMLDivElement>(null);
  const box = useRef<HTMLDivElement>(null);
  const drag = useRef<{ x: number; y: number; left: number; top: number } | null>(null);

  const q = query.trim().toLowerCase();
  const matches = useMemo(() => (q ? new Set(nodes.filter((n) => !n.ghost && t(n.w.name).toLowerCase().includes(q)).map((n) => n.key)) : null),
    [nodes, q, lang]);
  // The selected weapon's line back to where its tree starts.
  const line = useMemo(() => {
    const out = new Set<string>();
    for (let k = selected; k && !out.has(k); k = primary.get(k)) out.add(k);
    return out;
  }, [selected, primary]);

  const centre = (key: string | undefined, smooth = true) => {
    const p = key ? at.get(key) : undefined, el = box.current;
    if (!p || !el) return;
    el.scrollTo({ left: p.x + NODE_W / 2 - el.clientWidth / 2, top: p.y + NODE_H / 2 - el.clientHeight / 2, behavior: smooth ? 'smooth' : 'auto' });
  };
  useEffect(() => { centre(selected); }, [selected, at]);

  // The height left below the tree's place on the page.
  const [room, setRoom] = useState(0);
  useLayoutEffect(() => {
    const el = root.current, main = el?.closest<HTMLElement>('.main');
    if (!el || !main || full) return;
    const measure = () => {
      const top = el.getBoundingClientRect().top - main.getBoundingClientRect().top + main.scrollTop;
      setRoom(Math.floor(main.clientHeight - top - parseFloat(getComputedStyle(main).paddingBottom)));
    };
    measure();
    const watch = new ResizeObserver(measure);
    watch.observe(main);
    if (el.parentElement) watch.observe(el.parentElement); // what is above it may take more lines
    return () => watch.disconnect();
  }, [full]);

  // Going in or out keeps the middle of the view, or the selected weapon, in the middle.
  const middle = useRef<{ x: number; y: number } | null>(null);
  const toggle = () => {
    const el = box.current;
    if (el) middle.current = { x: el.scrollLeft + el.clientWidth / 2, y: el.scrollTop + el.clientHeight / 2 };
    onFull(!full);
  };
  const leave = useRef(toggle);
  leave.current = toggle;
  useLayoutEffect(() => {
    const el = box.current, m = middle.current;
    middle.current = null;
    if (selected) centre(selected, false);
    else if (el && m) el.scrollTo({ left: m.x - el.clientWidth / 2, top: m.y - el.clientHeight / 2 });
  }, [full]);
  useEffect(() => {
    if (!full) return;
    setOpenMenu(() => {
      const layers = document.querySelectorAll('[data-nav-scope]');
      if (layers[layers.length - 1] === root.current) leave.current();
      else window.dispatchEvent(new CustomEvent('mhf-back')); // another layer is open over it: that one closes
    });
    return () => setOpenMenu(null);
  }, [full]);
  // The weapons the search finds, in the canvas's order; the counter steps through them.
  const found = useMemo(() => (matches ? nodes.filter((n) => matches.has(n.key)).sort((a, b) => a.tree - b.tree || a.row - b.row || a.col - b.col) : []), [nodes, matches]);
  const [hit, setHit] = useState(0);
  useEffect(() => {
    setHit(0);
    centre(found[0]?.key);
  }, [found]);
  useEffect(() => { if (!selected) box.current?.scrollTo({ left: 0, top: 0 }); }, [cls]);

  const colours = wiki.rarityColors;
  return (
    <div ref={root} className={'weapon-tree' + (full ? ' full' : '')} data-nav-scope={full ? '' : undefined}
      style={full ? undefined : { '--tree-h': `max(68vh, ${room}px)` } as CSSProperties}>
      {full && bar && <div className="weapon-tree-bar">{bar}</div>}
      <div className="weapon-tree-body">
      <div className="weapon-tree-view">
        <button className="weapon-tree-full" onClick={toggle} aria-pressed={full} aria-label="Full screen" title={full ? 'Exit full screen (Esc)' : 'Full screen'}>
          <FullscreenIcon exit={full} />
        </button>
        {matches && (
          <button
            className="chip"
            style={{ position: 'absolute', top: 12, right: 60, zIndex: 2 }}
            disabled={found.length < 2}
            onClick={() => { const k = (hit + 1) % found.length; setHit(k); centre(found[k].key); }}
            title={found.length > 1 ? 'Next match' : undefined}
          >
            {found.length === 0 ? 'No weapon of this type matches' : `${hit + 1} / ${found.length}${found.length > 1 ? ' →' : ''}`}
          </button>
        )}
        <div
          ref={box}
          className="glass"
          style={{
            width: '100%', height: 'var(--tree-h)', overflow: 'auto', position: 'relative', cursor: 'grab',
            backgroundImage: 'radial-gradient(rgba(255, 236, 210, 0.07) 1px, transparent 1.2px)', backgroundSize: '22px 22px',
            touchAction: 'none', userSelect: 'none',
          }}
          onPointerDown={(e) => {
            if ((e.target as Element).closest('button') || !box.current) return;
            drag.current = { x: e.clientX, y: e.clientY, left: box.current.scrollLeft, top: box.current.scrollTop };
            box.current.setPointerCapture(e.pointerId);
          }}
          onPointerMove={(e) => {
            const d = drag.current, el = box.current;
            if (!d || !el) return;
            el.scrollLeft = d.left - (e.clientX - d.x);
            el.scrollTop = d.top - (e.clientY - d.y);
          }}
          onPointerUp={() => { drag.current = null; }}
          onPointerCancel={() => { drag.current = null; }}
        >
          <div style={{ position: 'relative', width, height }}>
            <svg width={width} height={height} style={{ position: 'absolute', inset: 0, pointerEvents: 'none' }} aria-hidden>
              {edges.map((e) => {
                const a = at.get(e.from), b = at.get(e.to);
                if (!a || !b) return null;
                const lit = (line.has(e.to) && line.has(e.from)) || e.from === selected;
                const dim = matches && !(matches.has(e.from) || matches.has(e.to));
                return (
                  <path key={`${e.from}-${e.to}`} d={path(a, b, e.extra)} fill="none"
                    stroke={lit ? 'var(--accent)' : 'rgba(255, 236, 210, 0.28)'} strokeWidth={lit ? 2.4 : 1.6}
                    strokeDasharray={e.extra ? '5 5' : undefined} opacity={dim ? 0.35 : 1} />
                );
              })}
            </svg>
            {nodes.map((n) => {
              const p = at.get(n.key)!;
              const on = n.key === selected, ghost = !!n.ghost;
              const dim = matches && !matches.has(n.key);
              const colour = colours?.[n.w.rarity - 1];
              return (
                <button
                  key={n.key}
                  onClick={() => onSelect(n.w)}
                  aria-pressed={on}
                  title={ghost ? `${t(n.w.name)} (${weaponClassName(wiki, n.w, lang)})` : t(n.w.name)}
                  style={{
                    position: 'absolute', left: p.x, top: p.y, width: NODE_W, height: NODE_H, display: 'flex', alignItems: 'center', gap: 8,
                    padding: '0 10px 0 5px', borderRadius: 9, font: 'inherit', fontSize: 13, color: 'var(--ink)', textAlign: 'left', cursor: 'pointer',
                    background: on ? 'rgba(242, 165, 65, 0.16)' : ghost ? 'rgba(24, 22, 20, 0.55)' : 'rgba(30, 27, 24, 0.94)',
                    border: `1px ${ghost ? 'dashed' : 'solid'} ${on ? 'var(--accent)' : line.has(n.key) ? 'rgba(242, 165, 65, 0.55)' : 'rgba(255, 236, 210, 0.14)'}`,
                    boxShadow: on ? '0 0 0 3px rgba(242, 165, 65, 0.18), 0 6px 18px rgba(0, 0, 0, 0.4)' : '0 3px 10px rgba(0, 0, 0, 0.3)',
                    opacity: dim ? 0.3 : ghost ? 0.72 : 1, transition: 'opacity .15s, border-color .15s, background .15s',
                  }}
                >
                  <SheetIcon icons={wiki.weaponIcons} sprite={n.w.iconSprite} />
                  {!wiki.weaponIcons && colour && <span aria-hidden style={{ width: 10, height: 10, borderRadius: 3, background: colour, flex: 'none', marginLeft: 6 }} />}
                  <span style={{ flex: 1, minWidth: 0, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', fontStyle: ghost ? 'italic' : undefined }}>
                    {t(n.w.name)}
                  </span>
                  {ghost && <span className="muted" style={{ fontSize: 11, flex: 'none' }}>{weaponClassName(wiki, n.w, lang)}{n.ghost === 'into' ? ' →' : ''}</span>}
                </button>
              );
            })}
          </div>
        </div>
      </div>
      {aside}
      </div>
    </div>
  );
}

// The rarity colours, with this class's icon in each.
export function RarityLegend({ wiki, cls }: { wiki: WikiData; cls: number }) {
  const colours = wiki.rarityColors;
  if (!colours) return null;
  return (
    <div style={{ display: 'flex', flexWrap: 'wrap', gap: 10, alignItems: 'center', fontSize: 12 }} aria-label="Rarity colours">
      <span className="muted">Rarity</span>
      {colours.map((c, n) => (
        <span key={n} style={{ display: 'inline-flex', alignItems: 'center', gap: 3 }}>
          {wiki.weaponIcons ? <SheetIcon icons={wiki.weaponIcons} sprite={cls * wiki.weaponIcons.columns + n} />
            : <span aria-hidden style={{ width: 10, height: 10, borderRadius: 3, background: c }} />}
          <span style={{ color: c }}>{n + 1}</span>
        </span>
      ))}
    </div>
  );
}
