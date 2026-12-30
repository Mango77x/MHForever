// Run with node --test tests/wikiGames.test.mjs (Node with TypeScript stripping).
import assert from 'node:assert/strict';
import test from 'node:test';
import { carry, columnName, gameOf, levelName, monsterName, questGroup, questGroups, shopFacts, weaponClassName, wikiGames } from '../src/wikiGames.ts';

const three = { game: 'mh3u' }, four = { game: 'mh4u' }, unite = { game: 'mhfu' };

test('3 Ultimate has its own weapon order and honors localized class names', () => {
  assert.equal(wikiGames.find((g) => g.id === three.game)?.title, 'Monster Hunter 3 Ultimate');
  assert.equal(Object.keys(gameOf(three).weaponClasses).length, 12);
  assert.equal(weaponClassName(three, { class: 9 }, 'en'), 'Type 10');
  assert.deepEqual([8, 11, 12, 13].map((n) => weaponClassName(three, { class: n }, 'en')),
    ['Switch Axe', 'Light Bowgun', 'Heavy Bowgun', 'Bow']);
  assert.equal(weaponClassName(three, { class: 12, className: { fr: 'Test' } }, 'fr'), 'Test');
  assert.equal(weaponClassName(four, { class: 9 }, 'en'), 'Charge Blade');
  assert.equal(weaponClassName(four, { class: 11 }, 'en'), 'Light Bowgun');
  assert.equal(weaponClassName(unite, { class: 9, className: { en: 'Test' } }, 'en'), 'Test');
});

test('item families use the icon numbers of each game, after type', () => {
  const family = gameOf(three).items;
  assert.equal(family.of({ icon: 28 }), 'ores');
  assert.equal(family.of({ type: 1, icon: 28 }), 'consumables');
  assert.equal(family.of({ type: 4 }), 'ammo');
  assert.equal(family.of({ icon: 63 }), 'monster');
  assert.equal(family.of({ icon: 40 }), 'decorations');
  assert.equal(family.of({}), 'other');
  assert.equal(gameOf(unite).items.of({ icon: 28 }), 'plants');
  assert.equal(gameOf(four).items.of({ icon: 28 }), 'monster');
});

test('village and port stock grows while merchant stocks are separate', () => {
  const item = { buy: 50 };
  assert.equal(shopFacts(three, 'village', item, [0, 1], 2).name, 'Moga Village store');
  assert.equal(shopFacts(three, 'guild', item, [1], 2).name, 'Port Tanzia store');
  assert.equal(shopFacts(three, 'guild', item, [0, 1], 2).when, 'From the start');
  assert.equal(shopFacts(three, 'merchant', item, [1], 5).when, 'Stock 2 of 5');
  assert.equal(shopFacts(unite, 'village', item, [0], 1).name, 'Pokke Village store');
  assert.equal(shopFacts(four, 'guild', item, [1], 2).name, 'Guild Store');
});

test('3 Ultimate does not inherit Freedom Unite or 4 Ultimate rules', () => {
  assert.deepEqual(gameOf(three).torso, { tree: 1, name: 'Torso Up' });
  const monsters = [{ id: 1, name: { en: 'A' } }, { id: 2, name: { en: 'A' } }];
  assert.equal(monsterName({ ...three, monsters }, 2, 'en'), 'A (2)');
  assert.equal(monsterName({ ...unite, monsters }, 2, 'en'), 'A');
  assert.equal(columnName({ ...three, dropColumns: ['low', 'high', 'g'] }, 2), 'G Rank');
  assert.equal(columnName(unite, 2), 'High Rank');
  assert.equal(carry(three, {}), undefined);
  assert.equal(carry(four, {}), 'No limit');
  assert.equal(questGroup(unite, { id: 11001 }), 'nekoht');
  assert.equal(levelName(four, 'g', 2, 'Lv'), 'G2');
  const quests = [{ id: 11001, group: 'port' }, { id: 11002, group: 'test_group' }];
  assert.deepEqual(questGroups({ ...three, quests }), [{ id: 'port', label: 'Port Tanzia' }, { id: 'test_group', label: 'Test group' }]);
  assert.equal(questGroups({ ...three, quests: [{ group: 'village' }] })[0].label, 'Moga Village');
});

test('Portable 3rd groups its quests by number and names its columns', () => {
  const third = { game: 'mhp3' };
  assert.equal(gameOf(third).title, 'Monster Hunter Portable 3rd');
  assert.deepEqual([[101, 1], [10501, 5], [10601, 6], [20101, 1], [40201, 1]].map(([id, level]) => questGroup(third, { id, level })),
    ['village', 'hallLow', 'hallHigh', 'training', 'other']);
  assert.equal(columnName(third, 2), 'High Rank');
  assert.equal(columnName(third, 0), 'First quests');
  assert.deepEqual(gameOf(third).drops.shown([[[1, 100, 1]], [[1, 100, 1]], null]), [1]);
  assert.deepEqual(gameOf(third).drops.shown([null, [[1, 100, 1]], [[2, 100, 1]]]), [0, 1, 2].filter((c) => c));
  assert.equal(gameOf(third).items.of({ icon: 57 }), 'scraps');
});

test('Freedom and Dos have their own quest groups and shops', () => {
  const one = { game: 'mhf1' }, dos = { game: 'mhdos', dropColumns: ['low', 'high', 'training'] };
  assert.deepEqual([1001, 2201, 3001, 3005, 4003, 10101, 20001].map((id) => questGroup(one, { id })),
    ['guildLow', 'guildHigh', 'guildLow', 'guildHigh', 'treasure', 'village', 'training']);
  assert.equal(gameOf(one).items.of({ icon: 4 }), 'bugs');
  assert.equal(shopFacts(one, 'peddler', { buy: 50 }, [1], 4).price, 'Price not known');
  assert.deepEqual(gameOf(one).drops.shown([[[1, 100]], null, [[2, 100]]]), [0, 2]);
  assert.equal(questGroup(dos, { id: 11001, group: 'town_low' }), 'town_low');
  assert.equal(columnName(dos, 1), 'High Rank');
  assert.equal(shopFacts(dos, 'shop_18', { buy: 50 }, [1], 6).when, 'Stock 2 of 6'); // its lists are not stages
});

test('Freedom 2 follows Freedom Unite without its G rank and Nekoht', () => {
  const two = { game: 'mhf2' };
  assert.deepEqual([1, 1001, 2201, 4001, 10101, 10501, 21001].map((id) => questGroup(two, { id })),
    ['guildLow', 'guildLow', 'guildHigh', 'treasure', 'village', 'village', 'training']);
  assert.deepEqual(questGroups(two).map((g) => g.id), ['village', 'guildLow', 'guildHigh', 'treasure', 'training']);
  assert.equal(columnName(two, 4), 'Training');
  assert.deepEqual(gameOf(two).drops.shown([null, [[1, 100]], [[2, 100]], null, null]), [1, 2]);
  assert.equal(gameOf(two).items.of({ id: 212, icon: 1 }), 'spheres');
  assert.equal(gameOf(two).items.of({ id: 425, icon: 1 }), 'monster');
  assert.equal(shopFacts(two, 'village', { buy: 50 }, [0], 5).name, 'Pokke Village store');
});
