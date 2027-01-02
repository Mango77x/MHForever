# 28 — Game wiki: Freedom 2's data

Where the wiki (`17-wiki.md`) finds Freedom 2's data in the player's copy, how it differs from Freedom Unite's, how it was
checked, and what is missing. Mapped on 2026-12-30 on the European release (ULES00851). Addresses and layouts only: the data
stays in the player's copy.

`mhf2 --iso <copy> --exe <executable> --extract-wiki <file>` reads the prepared executable and `DATA.BIN`, never a mod's
files. Freedom Unite is this game's expansion and keeps nearly all its tables, so both have one reader, `games/mhfu/wiki/`:
its `Format` holds what differs (counts, record sizes, offsets, text indices), with Freedom Unite's values by default, and
`games/mhf2/wiki/` gives Freedom 2's. The addresses are the `mh_wiki_*` entries of `games/mhf2/regions/ULES00851/symbols.toml`.
The North American release (ULUS10266) has other addresses, not mapped yet: it has no wiki (exit code 3).

## What differs from Freedom Unite

| | Freedom 2 | Freedom Unite |
|---|---|---|
| Items | 960 of 24 bytes | 1261, the same record |
| Blademaster weapons | 601 of 24 bytes | 1150, the same record |
| Gunner weapons | 171 of 24 bytes; a bow's element at +0x10 | 354 of 28; +0x11 |
| Armor | 327, 311, 305, 303 and 312 pieces of 32 bytes | 40 bytes |
| Descriptions | by the piece's own id | an index table |
| Create recipes | 24 bytes | 26 |
| Upgrades | 24 bytes: three materials, six next weapons | 28: four materials |
| Decorations, their recipes | 121, 24 bytes a recipe | 26 bytes |
| Sharpness bars | 6 colours | 7 |
| Skill activations | 16 bytes, with the points of each skill | 7 bytes, the points are fixed |
| Combinations | 158, records of 8 bytes | 172, 10 bytes |
| Monster drops | 40 bytes per monster: five columns | 52: seven |
| Capture and break rewards | 12 bytes: five columns | 14: six |
| Quest data | not encrypted, starts with `MHP2` | encrypted |

- Armor: u8 flags +2 (male, female, blademaster, gunner), u8 rarity - 1 +3, u32 price +4, u8 defense +8, five s8 resistances
  +9, u8 slots +14, five pairs of u8 tree and s8 points +22.
- Skill activations: u8 tree, u8, then six pairs of s8 points and u8 skill, up to a tree 0xFF. Most trees use -20, -15, -10, +10, +15
  and +20 as Freedom Unite's; some need 20 or 25 points where others need 15 or 20, so the points are read, not assumed.
- The menu text (DATA.BIN 3 to 7: English, French, German, Italian, Spanish) has Freedom Unite's 23 tables. Table 0 has the
  monsters from 93 and their full names from 171, weapon classes 314, elements 429, statuses 434, gallery notes 632, maps 699,
  skills 742, skill trees 971.
- Icons: the TMH container 9659. Its second image has 4 bits a pixel and 16 colours. The monster icons are the first seven rows
  of Freedom Unite's.

## Quests

Files 9649 to 9658 hold the texts, as Freedom Unite's (blocks: unused, English, German, French, Spanish, Italian). Files 9339 to
9648 hold each quest's data: +4 the header, +0xC the rewards, +0x18 the large monsters, +0x24 the gathering lists, and at
+0x34 the drops' column: 0 the first quests, 1 low rank, 2 high rank, 3 treasure, 4 training.

The key quests are bit 26 of the header's first u32, as in Freedom Unite: 46 quests. Of the 229 quests both games have under
the same id and name, 44 have the bit in Freedom 2, and all 44 have it in Freedom Unite. Bit 25 is the urgent quests'.

## Shops and the farm

- Shops (`lobby_task.ovl`): the village store has 5 stages, the guild store 7, the Pokke Points shop 5, and Granny 5 stocks; she
  sells at half price on the 4th and 5th (0x09941B68, the same code as Freedom Unite's).
- Mining Point (`game_sub.ovl`): three stages, each with a table per spot; records of u16 item, u8 weight, u8 quantity. The file
  joins a stage's spots.
- Insect Thicket: three stages, 6-byte records: u16 item, u8 weights[3], u8 quantity.
- The fields: the table every harvest draws from, and those of the Red and the Green Seed.
- Trenya's boat: 11 tiers for each of 6 destinations. A trip starts from tier 1, 3, 5 or 8 by its kind, then moves by -1 to +2
  by chance (0x09A895A8): the file lists the four tiers each kind can reach.

## How it was checked

- The addresses come from matching Freedom Unite's code, with its addresses masked, against this executable and its overlays,
  or from the tables' structure when the code differs.
- Records of the same name were compared between the two games (587 blademaster and 158 gunner weapons, 1428 armor pieces, 946
  items, 158 combinations, 122 decorations). The fields agree but for a few pieces the expansion changed and renamed skill trees.
- Every carve, reward, quest reward and gathering list adds up to 100%, and so do the farm's tables.
- Every reference exists, except to what the game itself leaves unnamed: a material of the Jolly Roger armor, and one weapon with
  its material ("dummy" in the menu text).
- Freedom Unite's own file is the same, byte for byte, before and after the reader took a `Format`.

## Not there yet

- The North American release.
- What is missing for Freedom Unite too: horn notes and bowgun ammunition as text, the names of breakable parts, the prices of
  the Pokke Points shop (shown as probable), the Mushroom Tree and the bee hives.
- Quest rewards of other kinds than the main and additional lists. 39 quests have data but no text on the disc.
