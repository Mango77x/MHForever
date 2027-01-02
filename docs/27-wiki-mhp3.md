# 27 — Game wiki: Portable 3rd's data

Where the wiki (`17-wiki.md`) finds Portable 3rd's data in the player's copy, how each table is laid out, how it was
checked, and what is missing. Mapped on 2026-12-30 on the HD Ver. (NPJB40001), with the English patch. Addresses and layouts
only: the data stays in the player's copy.

`mhp3-hd --iso <copy> --exe <executable> --extract-wiki <file>` reads the prepared executable and `DATA.BIN`, never a mod's
files. The reader is `games/mhp3/wiki/`; it uses Freedom Unite's for what the two games share (the text format, the quests'
cipher). The addresses are the `mh_wiki_*` entries of `games/mhp3/regions/NPJB40001/symbols.toml`. The PSP release
(ULJM05800) is another build with other addresses, not mapped yet: it has no wiki (exit code 3).

The patched and the original HD Ver. have the same executable and file list, so both are read with the same map. The one
language of the file is Japanese when most item names have Japanese letters, else English. Only the patched copy was read.

## Texts

DATA.BIN file 16 holds the menu text, in Freedom Unite's format: 49 tables. Table 1 is the items' names, 2 their
descriptions; from 3 on, each kind of equipment has its names, then its descriptions. Table 0 holds the rest: monsters from
383, weapon classes 569, elements 724, statuses 729, shelling 734, phials 737, maps 880, skill trees 923, skills 1024.

## Items, skills, decorations, combinations and shops

**Items.** 979 records of 20 bytes: u8 kind (1 ammunition, 2 a coating, 3 a decoration), u8 rarity - 1, u8 carry limit, u8
flags (8: used in the field), u8 icon, u8 colour, u32 buy price at +8, u32 sell price at +12, u16 decoration index at +16.

**Icons.** Image 0 of the TMH container 4074 (256x256, 4 bits a pixel, swizzled) with 31 palettes of 16 colours. A u32 table
gives an icon's sprite, another a colour's palette; a sprite is u16 u, v, width, height. A weapon's icon is its class's
sprite in the colour of its rarity.

**Skills.** 7 bytes per tree up to a 0xFF: the tree, then the skill at -20, -15, -10, +10, +15 and +20 points.

**Decorations.** 9 bytes per index: u8 slots, two pairs of u8 tree and s8 points.

**Combinations.** The list (117 pairs of u16), an index per item (u8 count, u8 first) and records of 10 bytes: u16 other
item, u16 result, u8 rate class, u8 quantity class. The rate is u8[7] by class; the quantity goes from the first byte of a
class's list to its u8 maximum. All 117 pairs have their record.

**Shops.** In `lobby_task.ovl`, two tables of 8 pointers to u16 item ids up to a 0xFFFF, one list per stage of progress. The
village's and the hall's hold the same lists.

## Equipment

The function at 0x0885D09C returns the record of a piece of equipment from its kind (0 to 17) and id. The tables follow each
other: armor (arms, chest, head, waist, legs), ranged weapons (bow, heavy bowgun, light bowgun), then the nine blade classes.

| | Blade (28 bytes) | Ranged (80) | Armor (40) |
|---|---|---|---|
| rarity - 1 (u8) | +2 | +2 | +5 |
| price (u32) | +4 | +8 | +8 |
| attack (u16) | +10 | +12 | |
| defense (u8) | +12 | +14 | +12 |
| affinity (s8) | +13 | +17 | |
| element, value / 10 | +14, +15 | +18, +19 (bow) | |
| status, value / 10 | +16, +17 | | |
| slots (u8) | +18 | +16 | +18 |

- Blades: +8 the sharpness bar (s16[6]: where each colour ends) and +9 its level (150 + 50 per level). +19 is a switch axe's
  phial or a gunlance's shelling (type n % 3, level n / 3 + 1). A switch axe's element or status with its sign bit set is
  its phial's: it is not shown as the weapon's.
- Armor: +4 flags (male, female, blademaster, gunner), +13 five s8 resistances (fire, water, thunder, dragon, ice), +28 five
  pairs of u8 tree and s8 points.
- Descriptions: a u16 table per kind (4-byte aligned): legs, waist, arms, chest, head, then the weapons in the order above.
- Recipes: 36 bytes, up to a kind 0xFF: u8 kind, u8 (not read), u16 id, four pairs of u16 item and quantity. For a
  decoration the id is the item's. A weapon's upgrades are 36 bytes too: its four materials, then at +16 up to four weapons
  it becomes.

## Quests

- Texts: files 4059 to 4073, lists of offsets to 0x48-byte headers: u32 fee +4, u32 reward +8, u32 time +0x10 (30 a
  second), u32 texts +0x18, u16 id +0x1C, u8 level +0x1E, u8 map +0x20, u8 target kind +0x28, u16 target +0x2C, u16 count
  +0x2E. File 4070 lists 13 quests again: an id is read once.
- Key quests: bit 14 of the header's first u32 (bit 13 is the urgent quests'). The code that reads it was not found, but the
  executable has the same quests by level, in two tables of pointers to u16 ids: 22 in the village (levels 1 to 6) and 30 in
  the hall (levels 3 to 8). Both lists are equal to the flag's.
- Data: one file per quest among 2842 to 4058, encrypted as Freedom Unite's (the moduli come before the multipliers here)
  and checked against its SHA-1. Block offsets: rewards +0x1C (12 bytes each: u8 kind, u8 flags, the list's offset at +8),
  monsters +0x20 (waves of 16 bytes, records of 0x30), gathering +0x60, and at +0x91 the column of the drops: 0 the first
  quests, 1 low rank, 2 high rank, 3 training.
- Gathering: a table of areas, each a list of 8-byte points with an offset to records of u8 percent, u8 quantity, u16 item.

## Drops

In `game_task.ovl`. Rewards: a first index per monster into a table of pointers, four per slot (a column each); lists of u16
percent, u16 item, u16 quantity. Slot 0 is the capture (`result.ovl`), the others the parts. Carves: a u32 pointer per
monster to 16-byte records, the first u16 an index into a pointer table per column; lists of u8 percent, u8 quantity, u16
item. The body's index is the monster's number and the tail's is 68 more. A u16 per monster is the same for its shiny drop.

## How it was checked

Every material, reward and gathered item exists. Every reward, carve and gathering list read adds up to 100%. Every quest
of the lists has its data. Icons and colours were looked at against their items.

## Monster icons

Image 3 of the icons' container (352 by 352, 4 bits a pixel, 64 palettes): 42 pixels each, eight to a row, in the order of the
monsters' ids, with one for the four Bnahabra. Each has its own palette, but from the 24th on it is the one before its number,
and the question mark (the 61st) is two before. The code that draws them was not found: the order and the palettes were told by
the pictures. Slagtoth (35) has none of its own.

## Not there yet

- The PSP release (ULJM05800).
- Monster notes, horn notes, bowgun ammunition, coatings, Felyne equipment, the farm.
- The shop of the points and the peddler: what they ask is not mapped.
- The names of the breakable parts. For eight monsters the last reward slot is given under a condition that is not known; it
  is left out, as are the carves that are neither the body nor the tail, and the quest rewards of other kinds.
- The number of draws of a capture or a part break.
