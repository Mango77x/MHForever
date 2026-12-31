// The wishlist (docs/31-wishlist.md), without the page: its entries, what they ask for together, and what the hunter has of it.
import type { WikiData, WikiMaterial } from './bridge';

export type WishItem = { type: 'item'; id: number; quantity: number; name: string };
export type WishPiece = { type: 'piece'; kind: string; id: number; name: string };
// The items one recipe of a piece needs: recipe tells a piece's recipes apart ('create0', 'upgrade').
export type WishMaterials = { type: 'materials'; kind: string; id: number; recipe: string; name: string; items: { id: number; quantity: number; name: string }[] };
export type Wish = WishItem | WishPiece | WishMaterials;
// What the hunter has: the pouch and the item box, and the equipment box, by "<kind>:<id>".
export type Owned = { items: Record<string, number>; pieces: Record<string, number> };
// A hunter of this copy, by the key of its files; own: has a list.
export type Hunter = { key: string; name: string; own: boolean };
// hunter: whose list it is, '' for the one every hunter shares; ownedBy: the name of the hunter `owned` is about.
export type Wishlist = { synced: boolean; hunter: string; hunters: Hunter[]; entries: Wish[]; owned: Owned | null; ownedBy: string; error?: string };

// A hunter's key: the name's UTF-8 bytes in hex (host::hunter_key); '' for a name that cannot have a list.
export function hunterKey(name: string): string {
  const bytes = [...new TextEncoder().encode(name)];
  return bytes.length > 64 || bytes.some((b) => b < 0x20) ? '' : bytes.map((b) => b.toString(16).padStart(2, '0')).join('');
}

export const kMostWanted = 9999;

export function wishKey(w: Wish): string {
  return w.type === 'item' ? `item:${w.id}` : w.type === 'piece' ? `piece:${w.kind}:${w.id}` : `materials:${w.kind}:${w.id}:${w.recipe}`;
}

export const hasWish = (list: Wish[], w: Wish) => list.some((x) => wishKey(x) === wishKey(w));

// An item already there is wanted that many times more; a piece or a recipe is there once.
export function addWish(list: Wish[], w: Wish): Wish[] {
  const at = list.findIndex((x) => wishKey(x) === wishKey(w));
  if (at < 0) return [...list, w];
  const there = list[at];
  if (there.type !== 'item' || w.type !== 'item') return list;
  return list.map((x, n) => (n === at ? { ...there, quantity: Math.min(kMostWanted, there.quantity + w.quantity) } : x));
}

export const removeWish = (list: Wish[], key: string) => list.filter((x) => wishKey(x) !== key);

export function setQuantity(list: Wish[], key: string, quantity: number): Wish[] {
  const n = Math.max(1, Math.min(kMostWanted, Math.floor(quantity) || 1));
  return list.map((x) => (x.type === 'item' && wishKey(x) === key ? { ...x, quantity: n } : x));
}

export type Need = { id: number; name: string; need: number; have?: number };
// Every item the list asks for, once: two recipes that need the same item need it twice.
export function itemNeeds(list: Wish[], owned: Owned | null): Need[] {
  const needs = new Map<number, Need>();
  const add = (id: number, quantity: number, name: string) => {
    const at = needs.get(id);
    if (at) at.need = Math.min(kMostWanted, at.need + quantity);
    else needs.set(id, { id, name, need: quantity, have: owned ? owned.items[id] ?? 0 : undefined });
  };
  for (const w of list) {
    if (w.type === 'item') add(w.id, w.quantity, w.name);
    if (w.type === 'materials') for (const m of w.items) add(m.id, m.quantity, m.name);
  }
  return [...needs.values()];
}

export const ownsPiece = (owned: Owned | null, w: { kind: string; id: number }) => (owned ? (owned.pieces[`${w.kind}:${w.id}`] ?? 0) > 0 : undefined);

type Named = { name: Record<string, string> };
export const nameIn = (x: Named | undefined, lang: string, fallback: string) => x?.name[lang] || x?.name.en || fallback;

export function materialsWish(wiki: Pick<WikiData, 'items'>, lang: string, piece: { kind: string; id: number; name: string }, recipe: string, list: WikiMaterial[]): WishMaterials {
  return { type: 'materials', ...piece, recipe,
    items: list.map((m) => ({ id: m.item, quantity: m.quantity, name: nameIn(wiki.items?.find((i) => i.id === m.item), lang, `#${m.item}`) })) };
}
