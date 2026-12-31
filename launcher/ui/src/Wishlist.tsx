import { createContext, useCallback, useContext, useEffect, useId, useMemo, useRef, useState, type ReactNode } from 'react';
import { api, type WikiData } from './bridge';
import { SheetIcon } from './WeaponTree';
import { addWish, hasWish, hunterKey, itemNeeds, nameIn, ownsPiece, removeWish, setQuantity, wishKey, type Wish, type Wishlist } from './wishes';

// The wishlist in the Wiki (docs/31-wishlist.md): the buttons that add to it, and its page.

type Shared = {
  list: Wishlist;
  add: (...wishes: Wish[]) => void;
  change: (f: (entries: Wish[]) => Wish[]) => void;
  look: (hunter: string) => Promise<Wish[]>;                    // what another list holds; nothing for a hunter without one
  addTo: (hunter: string, wishes: Wish[]) => Promise<Wish[]>;   // to any list, the shown one staying; makes a hunter's
  open: (hunter: string) => void;                              // another list of this copy
  put: (hunter: string, entries: Wish[] | null) => Promise<void>; // makes a hunter's list, or deletes it (null), and opens what is left
};
const none: Wishlist = { synced: false, hunter: '', hunters: [], entries: [], owned: null, ownedBy: '' };
const Context = createContext<Shared>({ list: none, add: () => {}, change: () => {}, look: async () => [], addTo: async () => [], open: () => {}, put: async () => {} });

const kLookEveryMs = 2000; // the game writes what the hunter has as it changes
const opened = new Map<string, string>(); // the list chosen for each copy, while the launcher runs

export function WishlistProvider({ gameId, discId, children }: { gameId: string; discId?: string; children: ReactNode }) {
  const copy = `${gameId}/${discId ?? ''}`;
  const [list, setList] = useState<Wishlist>(none);
  const [visit, setVisit] = useState(0); // counts the lists opened by hand
  const entries = useRef<Wish[]>([]);
  const hunter = useRef('');
  const saving = useRef(0); // while a change is on its way, what is read back is older than the page
  const turn = useRef(0);   // counts the lists shown: an answer about another one is dropped
  const loaded = useRef(false);

  useEffect(() => {
    const mine = ++turn.current;
    loaded.current = false;
    entries.current = [];
    setList((l) => ({ ...none, synced: l.synced, hunters: l.hunters, hunter: opened.get(copy) ?? '' }));
    if (!gameId) return;
    let last = '';
    const look = () => {
      if (saving.current) return;
      // Once shown, the same list: another hunter in the game does not change it under the player.
      api.mhf_getWishlist(gameId, loaded.current ? hunter.current : opened.get(copy) ?? null).then((r) => {
        if (turn.current !== mine || saving.current) return;
        loaded.current = true;
        hunter.current = r.hunter;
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
  }, [gameId, copy, visit]);

  const change = useCallback((f: (entries: Wish[]) => Wish[]) => {
    if (!gameId || !loaded.current) return; // never over a list that was not read yet
    const next = f(entries.current);
    if (next === entries.current) return;
    entries.current = next;
    setList((l) => ({ ...l, entries: next, error: undefined }));
    const mine = turn.current;
    ++saving.current;
    api.mhf_setWishlist(gameId, hunter.current, next)
      .then((r) => { if (turn.current === mine && entries.current === next) { entries.current = r.entries; setList(r); } })
      .catch(() => { if (turn.current === mine) setList((l) => ({ ...l, error: 'The wishlist could not be saved.' })); })
      .finally(() => { --saving.current; });
  }, [gameId]);
  const add = useCallback((...wishes: Wish[]) => change((l) => wishes.reduce(addWish, l)), [change]);
  const look = useCallback(async (to: string) => {
    const r = await api.mhf_getWishlist(gameId, to);
    return r.hunter === to ? r.entries : [];
  }, [gameId]);
  const queue = useRef<Promise<unknown>>(Promise.resolve()); // one at a time: each starts from what the one before left
  const addTo = useCallback((to: string, wishes: Wish[]) => {
    const mine = turn.current;
    const job = queue.current.then(async () => {
      ++saving.current; // nor is that list opened half way
      try {
        const r = await api.mhf_setWishlist(gameId, to, wishes.reduce(addWish, await look(to)));
        if (r.error) throw new Error(r.error);
        if (turn.current === mine) setList((l) => ({ ...l, hunters: r.hunters }));
        return r.entries;
      } finally { --saving.current; }
    });
    queue.current = job.catch(() => {});
    return job;
  }, [gameId, look]);
  const open = useCallback((to: string) => { opened.set(copy, to); setVisit((n) => n + 1); }, [copy]);
  const put = useCallback(async (to: string, what: Wish[] | null) => {
    const mine = turn.current;
    const failed = (error: string) => { if (turn.current === mine) setList((l) => ({ ...l, error })); };
    try {
      const r = await api.mhf_setWishlist(gameId, to, what);
      if (r.error) failed(r.error);
      else open(r.hunter);
    } catch { failed('The wishlist could not be saved.'); }
  }, [gameId, open]);
  const shared = useMemo(() => ({ list, add, change, look, addTo, open, put }), [list, add, change, look, addTo, open, put]);
  return <Context.Provider value={shared}>{children}</Context.Provider>;
}

export const useWishlist = () => useContext(Context);

// Which button of a page has its lists open.
const Choosing = createContext<{ id: string; set: (id: string) => void }>({ id: '', set: () => {} });

const quantityIn = (entries: Wish[], wishes: Wish[]) => {
  const at = wishes.length === 1 && wishes[0].type === 'item' ? entries.find((w) => wishKey(w) === wishKey(wishes[0])) : undefined;
  return at?.type === 'item' ? at.quantity : 0;
};

// Adds what it stands for: at once when there is only the shared list, else to the list the player picks. An item can be added
// again: one more.
export function WishButton({ wishes, children }: { wishes: Wish[]; children: ReactNode }) {
  const { list, add } = useWishlist();
  const { id, set } = useContext(Choosing);
  const me = useId();
  if (!wishes.length) return null;
  if (list.hunters.length > 0) {
    return (
      <>
        <button type="button" className="ghost mid" aria-expanded={id === me} onClick={() => set(id === me ? '' : me)}>+ {children}</button>
        {id === me && <PickList wishes={wishes} />}
      </>
    );
  }
  const item = wishes.length === 1 && wishes[0].type === 'item';
  const there = wishes.every((w) => hasWish(list.entries, w));
  const quantity = quantityIn(list.entries, wishes);
  return (
    <button type="button" className="ghost mid" disabled={there && !item} onClick={() => add(...wishes)}>
      {there && !item ? '✓' : '+'} {children}{quantity > 0 && ` (${quantity} wanted)`}
    </button>
  );
}

// The lists to add to, under the buttons; it stays open, for another one.
function PickList({ wishes }: { wishes: Wish[] }) {
  const { list, add, look, addTo } = useWishlist();
  const [others, setOthers] = useState<Record<string, Wish[]>>({});
  const [failed, setFailed] = useState(false);
  const lists = [{ key: '', name: 'Shared', own: true }, ...list.hunters];
  const keys = JSON.stringify(lists.filter((h) => h.own && h.key !== list.hunter).map((h) => h.key));
  useEffect(() => {
    let on = true;
    for (const key of JSON.parse(keys) as string[]) look(key).then((e) => { if (on) setOthers((o) => ({ ...o, [key]: e })); }).catch(() => {});
    return () => { on = false; };
  }, [keys, look]);
  const pick = (key: string) => {
    setFailed(false);
    if (key === list.hunter) return add(...wishes);
    addTo(key, wishes).then((e) => setOthers((o) => ({ ...o, [key]: e }))).catch(() => setFailed(true));
  };
  const item = wishes.length === 1 && wishes[0].type === 'item';
  return (
    <div role="group" aria-label="Which wishlist" style={{ order: 1, flexBasis: '100%', display: 'flex', flexWrap: 'wrap', alignItems: 'center', gap: 8 }}>
      <span className="muted">Add to</span>
      {lists.map((h) => {
        const entries = h.key === list.hunter ? list.entries : h.own ? others[h.key] ?? [] : [];
        const there = wishes.every((w) => hasWish(entries, w));
        const quantity = quantityIn(entries, wishes);
        return (
          <button key={h.key} type="button" className={'chip' + (there ? ' on' : '')} disabled={there && !item} onClick={() => pick(h.key)}>
            {there && '✓ '}{h.name}{quantity > 0 && ` (${quantity})`}{!h.own && ' · new list'}
          </button>
        );
      })}
      {failed && <span role="alert">The wishlist could not be saved.</span>}
    </div>
  );
}

export function WishButtons({ children }: { children: ReactNode }) {
  const [id, set] = useState('');
  const choosing = useMemo(() => ({ id, set }), [id]);
  return (
    <Choosing.Provider value={choosing}>
      <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8, margin: '14px 0 0' }} role="group" aria-label="Add to wishlist">{children}</div>
    </Choosing.Provider>
  );
}

const green = 'rgb(112, 214, 122)';

// Whose list is shown, and a new one for a hunter: one the game has loaded, or a name.
function Lists() {
  const { list, open, put } = useWishlist();
  const { hunter, hunters, entries } = list;
  const [making, setMaking] = useState(false);
  const [name, setName] = useState('');
  const without = hunters.filter((h) => !h.own);
  const key = hunterKey(name.trim());
  const there = hunters.some((h) => h.key === key && h.own);
  const make = (what: Wish[]) => { setMaking(false); setName(''); void put(key, what); };
  return (
    <div style={{ margin: '14px 0 0' }}>
      <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8 }} role="group" aria-label="Whose list">
        {[{ key: '', name: 'Shared', own: true }, ...hunters].filter((h) => h.own).map((h) => (
          <button key={h.key} type="button" className={'chip' + (h.key === hunter ? ' on' : '')} aria-pressed={h.key === hunter} onClick={() => h.key !== hunter && open(h.key)}>{h.name}</button>
        ))}
        <button type="button" className="chip" aria-expanded={making} onClick={() => setMaking(!making)}>+ Hunter's list</button>
      </div>
      {making && (
        <div style={{ display: 'flex', flexWrap: 'wrap', alignItems: 'center', gap: 8, margin: '12px 0 0' }}>
          {without.map((h) => <button key={h.key} type="button" className={'chip' + (h.key === key ? ' on' : '')} aria-pressed={h.key === key} onClick={() => setName(h.name)}>{h.name}</button>)}
          <input className="glass" value={name} maxLength={24} onChange={(e) => setName(e.target.value)} placeholder="Hunter's name, as in the game" aria-label="Hunter's name"
            style={{ width: 240, height: 42, padding: '0 12px', color: 'inherit', font: 'inherit' }} />
          <button type="button" className="ghost mid" disabled={!key || there} onClick={() => make([])}>Empty list</button>
          {entries.length > 0 && <button type="button" className="ghost mid" disabled={!key || there} onClick={() => make(entries)}>Copy this list</button>}
          {there && <span className="muted">This hunter has a list.</span>}
        </div>
      )}
    </div>
  );
}

export function WishlistPage({ wiki, lang, onItem, onPiece }: { wiki: WikiData; lang: string; onItem: (id: number) => void; onPiece: (kind: string, id: number) => void }) {
  const { list, change, put } = useWishlist();
  const { entries, owned, synced } = list;
  const mine = list.hunters.find((h) => h.key === list.hunter);
  const [asking, setAsking] = useState<'clear' | 'delete' | null>(null);
  useEffect(() => setAsking(null), [list.hunter]);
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
  const whose = mine ? `The game shows this list while ${mine.name} is loaded.` : 'The game shows this list for the hunters without one of their own.';
  const about = !synced ? 'What you have is not read from this game yet: the lists alone are kept.'
    : `${owned ? `What ${list.ownedBy || 'your hunter'} has: pouch, item box and equipment box, as you play.` : `Play once with ${mine?.name ?? 'your hunter'} and what you have shows here.`} ${whose} Y shows it.`;
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 12 }}>
        <div style={{ fontSize: 20, fontWeight: 600 }}>Wishlist</div>
        <span style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
          {asking ? (
            <>
              {asking === 'delete' ? `Delete ${mine?.name}'s list?` : 'Remove everything?'}
              <button type="button" className="ghost mid" onClick={() => { setAsking(null); if (asking === 'delete') void put(list.hunter, null); else change(() => []); }}>{asking === 'delete' ? 'Delete' : 'Remove'}</button>
              <button type="button" className="ghost mid" onClick={() => setAsking(null)}>Keep</button>
            </>
          ) : (
            <>
              {entries.length > 0 && <button type="button" className="ghost mid" onClick={() => setAsking('clear')}>Clear</button>}
              {mine && <button type="button" className="ghost mid" onClick={() => setAsking('delete')}>Delete list</button>}
            </>
          )}
        </span>
      </div>
      <Lists />
      <p className="muted" style={{ margin: '12px 0 0' }}>{about}</p>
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
