import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState, type ReactNode } from 'react';
import { api, type WikiData } from './bridge';
import { SheetIcon } from './WeaponTree';
import { addWish, hasWish, itemNeeds, nameIn, ownsPiece, removeWish, setQuantity, wishKey, type Wish, type Wishlist } from './wishes';

// The wishlist in the Wiki (docs/31-wishlist.md): the buttons that add to it, and its page.

type Shared = { list: Wishlist; add: (...wishes: Wish[]) => void; change: (f: (entries: Wish[]) => Wish[]) => void };
const none: Wishlist = { synced: false, entries: [], owned: null };
const Context = createContext<Shared>({ list: none, add: () => {}, change: () => {} });

const kLookEveryMs = 2000; // the game writes what the hunter has as it changes

export function WishlistProvider({ gameId, discId, children }: { gameId: string; discId?: string; children: ReactNode }) {
  const [list, setList] = useState<Wishlist>(none);
  const entries = useRef<Wish[]>([]);
  const saving = useRef(0); // while a change is on its way, what is read back is older than the page
  const turn = useRef(0);   // counts the copies shown: an answer about another one is dropped
  const loaded = useRef(false);

  useEffect(() => {
    const mine = ++turn.current;
    loaded.current = false;
    entries.current = [];
    setList(none);
    if (!gameId) return;
    let last = '';
    const look = () => {
      if (saving.current) return;
      api.mhf_getWishlist(gameId).then((r) => {
        if (turn.current !== mine || saving.current) return;
        loaded.current = true;
        const now = JSON.stringify(r);
        if (now === last) return;
        last = now;
        entries.current = r.entries;
        setList(r);
      }).catch(() => {});
    };
    look();
    const timer = setInterval(look, kLookEveryMs);
    return () => { ++turn.current; clearInterval(timer); };
  }, [gameId, discId]);

  const change = useCallback((f: (entries: Wish[]) => Wish[]) => {
    if (!gameId || !loaded.current) return; // never over a list that was not read yet
    const next = f(entries.current);
    if (next === entries.current) return;
    entries.current = next;
    setList((l) => ({ ...l, entries: next, error: undefined }));
    const mine = turn.current;
    ++saving.current;
    api.mhf_setWishlist(gameId, next)
      .then((r) => { if (turn.current === mine && entries.current === next) { entries.current = r.entries; setList(r); } })
      .catch(() => { if (turn.current === mine) setList((l) => ({ ...l, error: 'The wishlist could not be saved.' })); })
      .finally(() => { --saving.current; });
  }, [gameId]);
  const add = useCallback((...wishes: Wish[]) => change((l) => wishes.reduce(addWish, l)), [change]);
  const shared = useMemo(() => ({ list, add, change }), [list, add, change]);
  return <Context.Provider value={shared}>{children}</Context.Provider>;
}

export const useWishlist = () => useContext(Context);

// Adds what it stands for; once there, it says so (an item can be added again: one more).
export function WishButton({ wishes, children }: { wishes: Wish[]; children: ReactNode }) {
  const { list, add } = useWishlist();
  if (!wishes.length) return null;
  const there = wishes.every((w) => hasWish(list.entries, w));
  const item = wishes.length === 1 && wishes[0].type === 'item' ? wishes[0] : undefined;
  const wanted = item && list.entries.find((w) => wishKey(w) === wishKey(item));
  return (
    <button type="button" className="ghost mid" disabled={there && !item} onClick={() => add(...wishes)}>
      {there && !item ? <>✓ {children}</> : <>+ {children}</>}{wanted?.type === 'item' && ` (${wanted.quantity} wanted)`}
    </button>
  );
}

export function WishButtons({ children }: { children: ReactNode }) {
  return <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8, margin: '14px 0 0' }} role="group" aria-label="Add to wishlist">{children}</div>;
}

const green = 'rgb(112, 214, 122)';

export function WishlistPage({ wiki, lang, onItem, onPiece }: { wiki: WikiData; lang: string; onItem: (id: number) => void; onPiece: (kind: string, id: number) => void }) {
  const { list, change } = useWishlist();
  const { entries, owned, synced } = list;
  const [clearing, setClearing] = useState(false);
  const item = (id: number) => wiki.items?.find((i) => i.id === id);
  const itemName = (id: number, kept: string) => nameIn(item(id), lang, kept);
  const piece = (kind: string, id: number) => wiki.weapons?.find((w) => w.kind === kind && w.id === id) ?? wiki.armor?.find((a) => a.slot === kind && a.id === id);
  const pieceName = (w: { kind: string; id: number; name: string }) => (w.kind === 'item' ? itemName(w.id, w.name) : w.kind === 'set' ? w.name : nameIn(piece(w.kind, w.id), lang, w.name));
  const needs = itemNeeds(entries, owned);
  const missing = needs.filter((n) => n.have === undefined || n.have < n.need).length;
  const link = { background: 'none', border: 0, padding: 0, color: 'inherit', font: 'inherit', cursor: 'pointer', textAlign: 'left' as const };
  const heading = { margin: '20px 0 8px', fontSize: 12, fontWeight: 600, textTransform: 'uppercase' as const, letterSpacing: '0.06em' };
  const row = { display: 'flex', alignItems: 'center', gap: 12, padding: '5px 0', minHeight: 34 };
  const remove = (key: string, name: string) => <button type="button" className="ghost mid" aria-label={`Remove ${name}`} onClick={() => change((l) => removeWish(l, key))}>Remove</button>;
  const about = !synced ? 'What you have is not read from this game yet: the list alone is kept.'
    : owned ? 'What you have follows the game while you play: pouch, item box and equipment box. In the game, Y shows this list.'
      : 'Play once with your hunter and what you have shows here. In the game, Y shows this list.';
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 12 }}>
        <div style={{ fontSize: 20, fontWeight: 600 }}>Wishlist</div>
        {entries.length > 0 && (clearing
          ? <span style={{ display: 'flex', gap: 8, alignItems: 'center' }}>Remove everything?
            <button type="button" className="ghost mid" onClick={() => { change(() => []); setClearing(false); }}>Remove</button>
            <button type="button" className="ghost mid" onClick={() => setClearing(false)}>Keep</button></span>
          : <button type="button" className="ghost mid" onClick={() => setClearing(true)}>Clear</button>)}
      </div>
      <p className="muted" style={{ margin: '4px 0 0' }}>{about}</p>
      {list.error && <p role="alert" style={{ margin: '8px 0 0' }}>{list.error}</p>}
      {entries.length === 0 && <p style={{ margin: '18px 0 0' }}>Nothing yet. Open an item, a weapon or a piece of armor and add it, or the materials it needs.</p>}
      {entries.length > 0 && <div className="muted" style={heading}>Your list</div>}
      {entries.map((w) => {
        const key = wishKey(w);
        if (w.type === 'item') {
          const name = itemName(w.id, w.name);
          return (
            <div key={key} style={row}>
              <SheetIcon icons={wiki.itemIcons} sprite={item(w.id)?.iconSprite} />
              <button type="button" style={{ ...link, flex: 1 }} onClick={() => onItem(w.id)}>{name}</button>
              <input className="glass" type="number" min={1} max={9999} value={w.quantity} aria-label={`How many ${name}`} style={{ width: 76, height: 32, padding: '0 8px', color: 'inherit', font: 'inherit' }}
                onChange={(e) => { const n = Number(e.target.value); change((l) => setQuantity(l, key, n)); }} />
              {remove(key, name)}
            </div>
          );
        }
        const name = pieceName(w);
        const has = w.type === 'piece' ? ownsPiece(owned, w) : undefined;
        const sprite = wiki.weapons?.find((x) => x.kind === w.kind && x.id === w.id)?.iconSprite;
        const opens = w.kind === 'item' || piece(w.kind, w.id) !== undefined;
        return (
          <div key={key} style={row}>
            {w.kind === 'item' ? <SheetIcon icons={wiki.itemIcons} sprite={item(w.id)?.iconSprite} /> : <SheetIcon icons={wiki.weaponIcons} sprite={sprite} />}
            <span style={{ flex: 1 }}>
              {opens ? <button type="button" style={link} onClick={() => (w.kind === 'item' ? onItem(w.id) : onPiece(w.kind, w.id))}>{name}</button> : name}
              {w.type === 'materials' && <span className="muted"> · {w.recipe === 'upgrade' ? 'upgrade materials' : 'materials'}</span>}
            </span>
            {has !== undefined && <span style={{ color: has ? green : undefined }} className={has ? undefined : 'muted'}>{has ? '✓ Owned' : 'Not owned'}</span>}
            {remove(key, name)}
          </div>
        );
      })}
      {needs.length > 0 && (
        <>
          <div className="muted" style={heading}>Items needed{owned ? ` · ${missing ? `${missing} missing` : 'all there'}` : ''}</div>
          {needs.map((n) => {
            const done = n.have !== undefined && n.have >= n.need;
            return (
              <div key={n.id} style={{ ...row, minHeight: 28 }}>
                <SheetIcon icons={wiki.itemIcons} sprite={item(n.id)?.iconSprite} />
                <button type="button" style={{ ...link, flex: 1 }} onClick={() => onItem(n.id)}>{itemName(n.id, n.name)}</button>
                <span style={{ fontVariantNumeric: 'tabular-nums', color: done ? green : undefined }}>{n.have === undefined ? `×${n.need}` : `${done ? '✓ ' : ''}${n.have} / ${n.need}`}</span>
              </div>
            );
          })}
        </>
      )}
    </div>
  );
}
