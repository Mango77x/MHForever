// Run with node --test tests/wishlist.test.mjs (Node with TypeScript stripping). Made-up items.
import assert from 'node:assert/strict';
import test from 'node:test';
import { addWish, hasWish, hunterKey, itemNeeds, materialsWish, ownsPiece, removeWish, setQuantity, wishKey } from '../src/wishes.ts';

const ore = { type: 'item', id: 12, quantity: 1, name: 'Ore' };
const sword = { type: 'piece', kind: 'blade', id: 45, name: 'Sword' };
const wiki = { items: [{ id: 12, name: { en: 'Ore', fr: 'Minerai' } }, { id: 7, name: { en: 'Bone' } }] };
const recipe = materialsWish(wiki, 'fr', { kind: 'blade', id: 45, name: 'Sword' }, 'create0', [{ item: 12, quantity: 3 }, { item: 7, quantity: 2 }, { item: 99, quantity: 1 }]);

test('items add up, pieces and recipes are there once', () => {
  let list = [ore, sword, sword, recipe, recipe, { ...ore, quantity: 4 }].reduce(addWish, []);
  assert.deepEqual(list.map(wishKey), ['item:12', 'piece:blade:45', 'materials:blade:45:create0']);
  assert.equal(list[0].quantity, 5);
  assert.ok(hasWish(list, sword) && !hasWish(list, { ...sword, kind: 'gun' }) && !hasWish(list, { ...recipe, recipe: 'upgrade' }));
  list = setQuantity(list, 'item:12', 0);
  assert.equal(list[0].quantity, 1);
  assert.equal(setQuantity(list, 'item:12', 1e9)[0].quantity, 9999);
  assert.deepEqual(removeWish(list, 'piece:blade:45').map((w) => w.type), ['item', 'materials']);
});

test('what is needed counts every recipe, against what the hunter has', () => {
  assert.deepEqual(recipe.items.map((m) => m.name), ['Minerai', 'Bone', '#99']);
  const list = [ore, recipe, { ...recipe, recipe: 'upgrade' }];
  const owned = { items: { 12: 7, 7: 1 }, pieces: { 'blade:45': 1 } };
  assert.deepEqual(itemNeeds(list, owned).map((n) => [n.id, n.need, n.have]), [[12, 7, 7], [7, 4, 1], [99, 2, 0]]);
  assert.equal(itemNeeds(list, null)[0].have, undefined);
  assert.equal(ownsPiece(owned, sword), true);
  assert.equal(ownsPiece(owned, { kind: 'gun', id: 45 }), false);
  assert.equal(ownsPiece(null, sword), undefined);
});

test("a hunter's key is the one the launcher and the game give", () => {
  assert.equal(hunterKey('Ana'), '416e61');
  assert.equal(hunterKey('é'), 'c3a9');
  assert.equal(hunterKey(''), '');
  assert.equal(hunterKey('a\nb'), '');
  assert.equal(hunterKey('é'.repeat(33)), '');
});
