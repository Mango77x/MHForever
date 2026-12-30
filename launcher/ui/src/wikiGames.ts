import type { WikiData, WikiText } from './bridge';

// What the wiki page (Wiki.tsx) needs to know of each game beyond its file: the names the game's text does not give and
// the rules that differ from game to game. A new game is one entry here; what it leaves out is read from its file, or not
// shown.

export type Item = NonNullable<WikiData['items']>[number];
export type Quest = NonNullable<WikiData['quests']>[number];
export type DropLists = (number[][] | null)[] | undefined;
type Group = { id: string; label: string };
// What a shop asks for an item, and when it has it: `at` its stages (from 0) that sell it, out of `count`.
type Shop = { name: string; price?: (item: Item, at: number[]) => string; when?: (at: number[], count: number) => string };

export interface WikiGame {
  id: string;
  title: string;
  // The item families, 'all' first, and an item's; without them the items are one list.
  items?: { groups: Group[]; of: (i: Item) => string };
  // The quest groups and a quest's; without them, those the file gives (a quest's `group`).
  // level: a level's name in a group, when it is not its number.
  quests?: { groups: Group[]; of: (q: Quest) => string; level?: (group: string, level: number) => string | undefined };
  // Display names when the groups come directly from the file.
  questLabels?: Record<string, string>;
  // The weapon classes' names by number, where the file has none.
  weaponClasses?: Record<number, string>;
  // An item without `maxCarry` has no limit (else its limit is not known).
  noCarryLimit?: boolean;
  // The quest columns by number, for a file without `dropColumns`: their names, those a drop table shows, and the order
  // of a monster's quests.
  drops?: { columns: Record<number, string>; shown: (lists: DropLists) => number[]; order: number[] };
  // A drop table shows only the first line of an item its list has several times (with different quantities).
  firstDropOnly?: boolean;
  shops?: Record<string, Shop>;
  farm?: { name: string; mining: string; bugs: string; fishing: string; fields: string; boat: string; boatPlaces: string[] };
  // The maps' names where the game abbreviates them, and each night map's day map (it gathers like it: one place).
  places?: Record<number, string>;
  dayMap?: Record<number, number>;
  // Several monsters have the same name: they are numbered.
  numberedMonsters?: boolean;
  // The skill tree that counts the chest's skill points once more.
  torso?: { tree: number; name: string };
}

// "1", "2–4", "1, 3, 5": the stages (counted from 1) in a short form.
export function stages(list: number[]): string {
  const parts: string[] = [];
  for (let k = 0; k < list.length; ) {
    let end = k;
    while (end + 1 < list.length && list[end + 1] === list[end] + 1) end += 1;
    parts.push(end === k ? `${list[k] + 1}` : end === k + 1 ? `${list[k] + 1}, ${list[end] + 1}` : `${list[k] + 1}–${list[end] + 1}`);
    k = end + 1;
  }
  return parts.join(', ');
}
export const carry = (wiki: WikiData, item: Item) => item.maxCarry ?? (gameOf(wiki).noCarryLimit ? 'No limit' : undefined);
export const zenny = (n: number | undefined) => (n === undefined ? '' : `${n}z`);

// ------------------------------------------------------------------ Freedom Unite

// The item families, as the launcher sorts them: by the item's type (used in the field, ammunition, coating), else by
// its icon (the game draws each family with one icon: bones, ores, scales...).
const mhfuIconGroups: Record<number, string> = {
  1: 'monster', 9: 'monster', 10: 'monster', 14: 'monster', 23: 'monster', 24: 'monster', 31: 'monster', 32: 'monster',
  52: 'monster', 54: 'monster', 27: 'ores', 12: 'plants', 15: 'plants', 18: 'plants', 28: 'plants', 20: 'bugs', 5: 'fish',
  43: 'decorations', 55: 'spheres', 34: 'coins', 37: 'coins', 36: 'books', 51: 'ammo',
};
const grows = (at: number[], count: number) => (at[0] === 0 ? 'From the start' : `From stage ${at[0] + 1} of ${count} (it grows as you progress)`);

const mhfu: WikiGame = {
  id: 'mhfu',
  title: 'Monster Hunter Freedom Unite',
  items: {
    groups: [
      { id: 'all', label: 'All' }, { id: 'consumables', label: 'Consumables' }, { id: 'ammo', label: 'Ammo & coatings' },
      { id: 'monster', label: 'Monster materials' }, { id: 'ores', label: 'Ores' }, { id: 'plants', label: 'Plants & mushrooms' },
      { id: 'bugs', label: 'Bugs' }, { id: 'fish', label: 'Fish' }, { id: 'decorations', label: 'Decorations' },
      { id: 'spheres', label: 'Armor spheres' }, { id: 'coins', label: 'Coins & tickets' }, { id: 'books', label: 'Books & guides' },
      { id: 'other', label: 'Other' },
    ],
    of: (i) => (i.type === 1 ? 'consumables' : i.type === 2 || i.type === 4 ? 'ammo' : (i.icon !== undefined && mhfuIconGroups[i.icon]) || 'other'),
  },
  // By the quest's number: the Village Elder's (10000s), Nekoht's (11000s), the Guild's (low rank below 2000, high rank
  // 2000s, G rank 3000s), the treasure quests (4000s) and the Training School's (20000s).
  quests: {
    groups: [
      { id: 'village', label: 'Village Elder' }, { id: 'nekoht', label: 'Nekoht' }, { id: 'guildLow', label: 'Guild · Low Rank' },
      { id: 'guildHigh', label: 'Guild · High Rank' }, { id: 'guildG', label: 'Guild · G Rank' }, { id: 'treasure', label: 'Treasure' },
      { id: 'training', label: 'Training' },
    ],
    of: ({ id }) => (id >= 20000 ? 'training' : id >= 11000 ? 'nekoht' : id >= 10000 ? 'village' : id >= 4000 ? 'treasure'
      : id >= 3000 ? 'guildG' : id >= 2000 ? 'guildHigh' : 'guildLow'),
  },
  // A quest's column (byte 0x44 of the quest): which of a monster's drop lists it uses.
  drops: {
    columns: { 0: 'First Guild quests', 1: 'Low Rank', 2: 'High Rank', 3: 'Treasure', 4: 'Training', 5: 'G Rank' },
    // Low, high and G rank, and the first Guild quests' own when they differ from low rank.
    shown: (lists) => {
      if (!lists) return [];
      const own = JSON.stringify(lists[0] ?? null) !== JSON.stringify(lists[1] ?? null);
      return [...(own ? [0] : []), 1, 2, 5].filter((c) => lists[c]);
    },
    order: [0, 1, 2, 5, 3, 4],
  },
  firstDropOnly: true,
  // The shops, as the launcher names them (the game's text has no names for its shopkeepers).
  shops: {
    village: { name: 'Pokke Village store', when: grows },
    guild: { name: 'Guild store', when: grows },
    // Granny sells at half price on her 4th and 5th stocks.
    granny: {
      name: 'Granny',
      price: ({ buy = 0 }, at) => {
        const half = at.filter((n) => n >= 3), low = `${Math.floor(buy / 2)}z`;
        return !half.length ? `${buy}z` : half.length === at.length ? `${low} (half price)` : `${buy}z, ${low} on stock ${stages(half)}`;
      },
      when: (at, count) => (at.length === count ? 'Every day' : `On some days: stock ${stages(at)} of ${count} (one a day)`),
    },
    // Read as asking the item's price in points (not confirmed).
    pokke_points: { name: 'Pokke Points shop', price: ({ buy = 0 }) => `${buy} Pokke Points (probably)`, when: grows },
  },
  farm: {
    name: 'Pokke Farm', mining: 'Mining Point', bugs: 'Insect Thicket', fishing: 'Fishing Pier', fields: 'Fields', boat: "Trenya's Boat",
    // Trenya's destinations, in the game's order (named by the launcher).
    boatPlaces: ['Snowy Mountains', 'Jungle', 'Desert', 'Swamp', 'Forest and Hills', 'Volcano', 'Great Forest'],
  },
  // The game's map names are abbreviated ("Frst&Hills(Day)"): the main maps get the launcher's names.
  places: {
    2: 'Forest and Hills', 3: 'Desert', 4: 'Swamp', 5: 'Volcano', 6: 'Jungle', 11: 'Snowy Mountains',
    26: 'Old Jungle', 27: 'Old Desert', 28: 'Old Swamp', 29: 'Old Volcano', 30: 'Great Forest',
  },
  dayMap: { 16: 2, 17: 3, 18: 4, 19: 5, 20: 6, 21: 11, 31: 30 },
  torso: { tree: 1, name: 'Torso Inc' },
};

// ------------------------------------------------------------------ Freedom 2

// Freedom Unite is its expansion: the same families, shops and maps, without G rank, Nekoht and the Great Forest. Its armor
// spheres share an icon with other items, so they are told by their number.
const mhf2: WikiGame = {
  ...mhfu,
  id: 'mhf2',
  title: 'Monster Hunter Freedom 2',
  items: { groups: mhfu.items!.groups, of: (i) => (i.id >= 211 && i.id <= 215 ? 'spheres' : mhfu.items!.of(i)) },
  quests: {
    groups: mhfu.quests!.groups.filter((g) => g.id !== 'nekoht' && g.id !== 'guildG'),
    of: ({ id }) => (id >= 20000 ? 'training' : id >= 10000 ? 'village' : id >= 4000 ? 'treasure' : id >= 2000 ? 'guildHigh' : 'guildLow'),
  },
  // A quest's column (byte 0x34 of its data).
  drops: {
    columns: { 0: 'First quests', 1: 'Low Rank', 2: 'High Rank', 3: 'Treasure', 4: 'Training' },
    shown: (lists) => mhfu.drops!.shown(lists).filter((c) => c < 5),
    order: [0, 1, 2, 3, 4],
  },
};

// ------------------------------------------------------------------ Freedom

const mhf1IconGroups: Record<number, string> = {
  1: 'monster', 9: 'monster', 10: 'monster', 14: 'monster', 23: 'monster', 31: 'monster', 32: 'monster', 27: 'ores',
  12: 'plants', 15: 'plants', 18: 'plants', 28: 'plants', 4: 'bugs', 20: 'bugs', 5: 'fish', 34: 'coins', 37: 'coins', 36: 'books',
};

const mhf1: WikiGame = {
  id: 'mhf1',
  title: 'Monster Hunter Freedom',
  items: {
    groups: mhfu.items!.groups.filter((g) => g.id !== 'decorations' && g.id !== 'spheres'),
    of: (i) => (i.type === 1 ? 'consumables' : i.type === 2 ? 'ammo' : (i.icon !== undefined && mhf1IconGroups[i.icon]) || 'other'),
  },
  // By the quest's number.
  quests: {
    groups: [
      { id: 'village', label: 'Village' }, { id: 'guildLow', label: 'Guild · Low Rank' }, { id: 'guildHigh', label: 'Guild · High Rank' },
      { id: 'treasure', label: 'Treasure' }, { id: 'training', label: 'Training' },
    ],
    of: ({ id }) => (id >= 20000 ? 'training' : id >= 10000 ? 'village' : id >= 4001 && id <= 4005 ? 'treasure'
      : id === 3001 || id === 3002 ? 'guildLow' : id >= 2000 ? 'guildHigh' : 'guildLow'),
  },
  // A quest's column (byte 0x36 of its data).
  drops: {
    columns: { 0: 'Village, Guild 1–3★', 1: 'Guild 4–5★', 2: 'Guild 6–8★', 3: 'Training', 4: 'Event', 5: 'Treasure' },
    shown: (lists) => [0, 1, 2].filter((c) => lists?.[c]),
    order: [0, 1, 2, 5, 4, 3],
  },
  // The launcher's names, from what they sell. Area 87's place in the game is not known.
  shops: {
    store: { name: 'General store', when: grows },
    books: { name: 'Book shop', when: grows },
    store_87: { name: 'General store (area 87)' },
    peddler: {
      name: 'Peddler', price: () => 'Price not known',
      when: (at, count) => (at.length === count ? 'Always' : `At random: stock ${stages(at)} of ${count} (one at a time)`),
    },
  },
  farm: { name: 'Farm', mining: 'Mining', bugs: 'Bug catching', fishing: 'Fishing', fields: 'Fields', boat: '', boatPlaces: [] },
  numberedMonsters: true,
  torso: { tree: 43, name: 'Torso Inc' },
};

// ------------------------------------------------------------------ Dos

const mhdos: WikiGame = {
  id: 'mhdos',
  title: 'Monster Hunter Dos',
  items: { groups: mhfu.items!.groups.filter((g) => g.id !== 'spheres'), of: mhfu.items!.of },
  // As the quest counters list them; the names come from the quests' titles and clients.
  quests: {
    groups: [
      { id: 'village', label: 'Village' }, { id: 'village_urgent', label: 'Village · Urgent' },
      { id: 'village_training', label: 'Village · Training' }, { id: 'town_low', label: 'Town · Low Rank' },
      { id: 'town_high', label: 'Town · High Rank' }, { id: 'town_test', label: 'Town · Tests' },
      { id: 'town_defense', label: 'Town · Defense' }, { id: 'town_tournament', label: 'Town · Tournament' },
      { id: 'town_training', label: 'Town · Training' },
    ],
    of: (q) => q.group ?? 'other',
  },
  // The other shopkeepers have no known name: they keep their number.
  shops: {
    village: { name: 'Village store', when: grows },
    village_market: { name: 'Village market', when: grows },
    town: { name: 'Town store', when: grows },
    shop_40: { name: 'Shop 40', when: grows },
    shop_106: { name: 'Shop 106', when: grows },
  },
  numberedMonsters: true,
  torso: { tree: 43, name: 'Torso Up' },
};

// ------------------------------------------------------------------ 3 Ultimate

// The same families use different icon numbers on this cartridge. A few icons cover more than one family.
const mh3uIconGroups: Record<number, string> = {
  2: 'monster', 4: 'monster', 10: 'monster', 11: 'monster', 15: 'monster', 24: 'monster', 32: 'monster', 33: 'monster',
  36: 'monster', 44: 'monster', 52: 'monster', 55: 'monster', 63: 'monster', 6: 'fish', 13: 'plants', 16: 'plants',
  19: 'plants', 21: 'bugs', 28: 'ores', 35: 'coins', 37: 'books', 38: 'coins', 40: 'decorations', 43: 'ammo',
  50: 'coins', 53: 'charms', 54: 'spheres',
};

const mh3u: WikiGame = {
  id: 'mh3u',
  title: 'Monster Hunter 3 Ultimate',
  items: {
    groups: [
      { id: 'all', label: 'All' }, { id: 'consumables', label: 'Consumables' }, { id: 'ammo', label: 'Ammo & coatings' },
      { id: 'monster', label: 'Monster materials' }, { id: 'ores', label: 'Ores & fossils' }, { id: 'plants', label: 'Plants & mushrooms' },
      { id: 'bugs', label: 'Bugs' }, { id: 'fish', label: 'Fish' }, { id: 'decorations', label: 'Jewels' },
      { id: 'charms', label: 'Charms' }, { id: 'spheres', label: 'Armor spheres' }, { id: 'coins', label: 'Coins & tickets' },
      { id: 'books', label: 'Books & guides' }, { id: 'other', label: 'Other' },
    ],
    of: (i) => (i.type === 1 ? 'consumables' : i.type === 2 || i.type === 4 ? 'ammo' : (i.icon !== undefined && mh3uIconGroups[i.icon]) || 'other'),
  },
  questLabels: { village: 'Moga Village', port: 'Port Tanzia' },
  shops: {
    village: { name: 'Moga Village store', when: grows },
    guild: { name: 'Port Tanzia store', when: grows },
  },
  // The reader keeps the same class numbers as 4 Ultimate, skipping Charge Blade and Insect Glaive.
  weaponClasses: {
    0: 'Great Sword', 1: 'Long Sword', 2: 'Sword & Shield', 3: 'Dual Blades', 4: 'Hammer', 5: 'Hunting Horn',
    6: 'Lance', 7: 'Gunlance', 8: 'Switch Axe', 11: 'Light Bowgun', 12: 'Heavy Bowgun', 13: 'Bow',
  },
  numberedMonsters: true,
  torso: { tree: 1, name: 'Torso Up' },
};

// ------------------------------------------------------------------ 4 Ultimate

const numbered = (at: number[], count: number) => `${at.length === 1 ? 'Stage' : 'Stages'} ${stages(at)} of ${count}`;
// Its families by the icon, as Freedom Unite's.
const mh4uIconGroups: Record<number, string> = {
  1: 'plants', 3: 'plants', 8: 'plants', 31: 'plants', 2: 'fish', 6: 'bugs', 9: 'ores',
  5: 'monster', 10: 'monster', 11: 'monster', 12: 'monster', 13: 'monster', 14: 'monster', 17: 'monster', 28: 'monster', 29: 'monster',
  50: 'monster', 83: 'monster', 49: 'scraps', 44: 'decorations', 41: 'spheres', 36: 'coins', 40: 'coins', 87: 'coins', 43: 'books',
};

const mh4u: WikiGame = {
  id: 'mh4u',
  title: 'Monster Hunter 4 Ultimate',
  items: {
    groups: [
      { id: 'all', label: 'All' }, { id: 'consumables', label: 'Consumables' }, { id: 'ammo', label: 'Ammo & coatings' },
      { id: 'monster', label: 'Monster materials' }, { id: 'scraps', label: 'Scraps' }, { id: 'ores', label: 'Ores' },
      { id: 'plants', label: 'Plants & mushrooms' }, { id: 'bugs', label: 'Bugs' }, { id: 'fish', label: 'Fish' },
      { id: 'decorations', label: 'Decorations' }, { id: 'spheres', label: 'Armor spheres' }, { id: 'coins', label: 'Coins & tickets' },
      { id: 'books', label: 'Books & guides' }, { id: 'other', label: 'Other' },
    ],
    of: (i) => (i.type === 1 ? 'consumables' : i.type === 2 || i.type === 4 ? 'ammo' : (i.icon !== undefined && mh4uIconGroups[i.icon]) || 'other'),
  },
  quests: {
    groups: [
      { id: 'caravan', label: 'Caravan' }, { id: 'gathering', label: 'Gathering Hall' }, { id: 'g', label: 'Elder Hall · G Rank' },
      { id: 'arena', label: 'Arena' }, { id: 'expedition', label: 'Expedition' }, { id: 'training', label: 'Training' },
    ],
    of: (q) => q.group ?? 'other',
    level: (group, level) => (group === 'g' ? `G${level}` : undefined),
  },
  shops: {
    // The order of their stages is read from the game's numbers, not from its code: told as numbers only.
    village: { name: 'Village store', when: numbered },
    guild: { name: 'Guild Store', when: numbered },
    elder_hall: { name: 'Elder Hall Guild Store', when: numbered },
    // Six stocks, not stages: one at a time, at random.
    merchant: { name: 'Merchant', when: (at, count) => (at.length === count ? 'Always' : `At random: stock ${stages(at)} of ${count} (one at a time)`) },
  },
  weaponClasses: ['Great Sword', 'Long Sword', 'Sword & Shield', 'Dual Blades', 'Hammer', 'Hunting Horn', 'Lance', 'Gunlance',
    'Switch Axe', 'Charge Blade', 'Insect Glaive', 'Light Bowgun', 'Heavy Bowgun', 'Bow'],
  noCarryLimit: true,
  numberedMonsters: true,
  torso: { tree: 1, name: 'Torso Up' },
};

// ------------------------------------------------------------------ Portable 3rd

// The monster families' icons are nearly Freedom Unite's; scraps, wood and charms have their own.
const mhp3IconGroups: Record<number, string> = {
  9: 'monster', 10: 'monster', 14: 'monster', 23: 'monster', 31: 'monster', 32: 'monster', 54: 'monster', 58: 'monster',
  57: 'scraps', 27: 'ores', 12: 'plants', 15: 'plants', 18: 'plants', 60: 'plants', 20: 'bugs', 5: 'fish', 43: 'decorations',
  56: 'charms', 55: 'spheres', 34: 'coins', 37: 'coins', 36: 'books',
};

const mhp3: WikiGame = {
  id: 'mhp3',
  title: 'Monster Hunter Portable 3rd',
  items: {
    groups: [
      { id: 'all', label: 'All' }, { id: 'consumables', label: 'Consumables' }, { id: 'ammo', label: 'Ammo & coatings' },
      { id: 'monster', label: 'Monster materials' }, { id: 'scraps', label: 'Scraps' }, { id: 'ores', label: 'Ores' },
      { id: 'plants', label: 'Plants & mushrooms' }, { id: 'bugs', label: 'Bugs' }, { id: 'fish', label: 'Fish' },
      { id: 'decorations', label: 'Decorations' }, { id: 'charms', label: 'Charms' }, { id: 'spheres', label: 'Armor spheres' },
      { id: 'coins', label: 'Coins & tickets' }, { id: 'books', label: 'Books & guides' }, { id: 'other', label: 'Other' },
    ],
    of: (i) => (i.type === 1 ? 'consumables' : i.type === 2 || i.type === 4 ? 'ammo' : (i.icon !== undefined && mhp3IconGroups[i.icon]) || 'other'),
  },
  // By the quest's number: the village's below 1000, the Gathering Hall's from 10000 (high rank from its sixth star), the
  // training ones from 20000. What the others have in common is not known.
  quests: {
    groups: [
      { id: 'village', label: 'Yukumo Village' }, { id: 'hallLow', label: 'Gathering Hall · Low Rank' },
      { id: 'hallHigh', label: 'Gathering Hall · High Rank' }, { id: 'training', label: 'Training' }, { id: 'other', label: 'Other' },
    ],
    of: ({ id, level }) => (id < 1000 ? 'village' : id >= 10000 && id < 11000 ? (level >= 6 ? 'hallHigh' : 'hallLow') : id >= 20000 && id < 21000 ? 'training' : 'other'),
  },
  // A quest's column (byte 0x91 of its data).
  drops: {
    columns: { 0: 'First quests', 1: 'Low Rank', 2: 'High Rank', 3: 'Training' },
    shown: (lists) => {
      if (!lists) return [];
      const own = JSON.stringify(lists[0] ?? null) !== JSON.stringify(lists[1] ?? null);
      return [...(own ? [0] : []), 1, 2].filter((c) => lists[c]);
    },
    order: [0, 1, 2, 3],
  },
  shops: { village: { name: 'Yukumo Village store', when: grows }, guild: { name: 'Gathering Hall store', when: grows } },
  places: { 1: 'Deserted Island', 2: 'Sandy Plains', 3: 'Flooded Forest', 12: 'Misty Peaks' },
  dayMap: { 14: 1, 15: 2, 16: 3, 17: 4, 18: 5, 19: 12 },
  numberedMonsters: true,
  torso: { tree: 1, name: 'Torso Up' },
};

// The games that have a wiki, by the launcher's game id (Launcher::wiki_schema has the same).
export const wikiGames: WikiGame[] = [mhfu, mhf2, mhf1, mhdos, mh4u, mh3u, mhp3];
// The game a file was read from.
export const gameOf = (wiki: WikiData): WikiGame => wikiGames.find((g) => g.id === wiki.game) ?? { id: wiki.game, title: wiki.game };

// ------------------------------------------------------------------ what the page asks

// The names of the ranks a file gives as words; another word is shown as it is ("guild_low": "Guild low").
export const rankNames: Record<string, string> = { low: 'Low Rank', high: 'High Rank', g: 'G Rank', all: 'Any rank' };
const words = (id: string) => {
  const text = id.replace(/([a-z])([A-Z])/g, '$1 $2').replace(/[_-]+/g, ' ').toLowerCase().trim();
  return text.charAt(0).toUpperCase() + text.slice(1);
};
export const rankName = (rank: string) => rankNames[rank] ?? words(rank);

export function weaponClassName(wiki: WikiData, weapon: { class: number; className?: WikiText }, lang: string): string {
  return weapon.className?.[lang] ?? weapon.className?.en ?? gameOf(wiki).weaponClasses?.[weapon.class] ?? `Type ${weapon.class + 1}`;
}

export function questGroup(wiki: WikiData, q: Quest): string {
  return gameOf(wiki).quests?.of(q) ?? q.group ?? 'other';
}
// A quest level's name: the game's own ("G1"), else its number after `word` ("Lv 3").
export const levelName = (wiki: WikiData, group: string, level: number, word: string) => gameOf(wiki).quests?.level?.(group, level) ?? `${word} ${level}`;
export function questGroups(wiki: WikiData): Group[] {
  const { quests, questLabels } = gameOf(wiki);
  if (quests) return quests.groups;
  return [...new Set((wiki.quests ?? []).map((q) => questGroup(wiki, q)))].map((id) => ({ id, label: questLabels?.[id] ?? words(id) }));
}

// A quest column's name, empty when it has none.
export function columnName(wiki: WikiData, column: number | undefined): string {
  if (column === undefined) return '';
  const named = wiki.dropColumns?.[column];
  return named !== undefined ? rankName(named) : gameOf(wiki).drops?.columns[column] ?? '';
}
// The columns a drop table shows: the game's choice, else each that has something.
export function shownColumns(wiki: WikiData, lists: DropLists): number[] {
  const drops = gameOf(wiki).drops;
  if (drops && !wiki.dropColumns) return drops.shown(lists);
  return (lists ?? []).flatMap((l, c) => (l?.length ? [c] : []));
}
// An item's lines in a drop list.
export function dropLines(wiki: WikiData, list: number[][] | null | undefined, item: number): number[][] {
  const lines = (list ?? []).filter((r) => r[0] === item);
  return gameOf(wiki).firstDropOnly ? lines.slice(0, 1) : lines;
}
// A monster's name. Those the game's text does not tell apart get their place among them: "Rajang", "Rajang (2)".
export function monsterName(wiki: WikiData, id: number, lang: string): string {
  const name = (m: { name: WikiText } | undefined) => (m ? m.name[lang] ?? m.name.en ?? '' : '');
  const own = name(wiki.monsters?.find((m) => m.id === id));
  if (!own) return `Monster #${id}`;
  if (!gameOf(wiki).numberedMonsters) return own;
  const place = (wiki.monsters ?? []).filter((m) => name(m) === own).findIndex((m) => m.id === id);
  return place > 0 ? `${own} (${place + 1})` : own;
}
// Where a column's quests come in a monster's list.
export function columnOrder(wiki: WikiData, column: number | undefined): number {
  const order = gameOf(wiki).drops?.order;
  return order && !wiki.dropColumns ? order.indexOf(column ?? 9) : column ?? 99;
}

export function shopFacts(wiki: WikiData, id: string, item: Item, at: number[], count: number): { name: string; price: string; when: string } {
  const shop = gameOf(wiki).shops?.[id];
  return {
    name: shop?.name ?? words(id),
    price: shop?.price ? shop.price(item, at) : zenny(item.buy),
    when: !at.length ? 'On a condition of its own, apart from the stages' : shop?.when ? shop.when(at, count) : count > 1 && at.length < count ? `Stock ${stages(at)} of ${count}` : '',
  };
}
