# 29 — Game wiki: Freedom's data

Where the wiki (`17-wiki.md`) finds Freedom's data in the player's copy, how each table is laid out, how it was checked, and
what is missing. Mapped on 2026-12-30 on the European release (ULES00318 v1.01). Addresses and layouts only: the data stays
in the player's copy.

`mhf1 --iso <copy> --exe <executable> --extract-wiki <file>` reads the prepared executable and `DATA.BIN`, never a mod's
files. The reader is `games/mhf1/wiki/`; it uses Freedom Unite's for what the two games share (the text format, the
executable). The addresses are the `mh_wiki_*` entries of `games/mhf1/regions/ULES00318/symbols.toml`. The other releases
(North America, Japan) and Freedom DX have none yet: no wiki (exit code 3). Freedom DX Europe leaves this release's
addresses as they are (`16-mhf1-module.md`), but no copy was there to check its tables.

Freedom runs an earlier version of Freedom 2's engine. Its records are smaller; it has seven weapon classes, and no table
of decorations.

## Texts

DATA.BIN files 3 to 7 hold the menu text in English, French, German, Italian and Spanish, in Freedom Unite's format: 23
tables. Tables 1 and 2 are the items' names and descriptions, 3 and 4 the blades', 5 and 6 the guns', 7 to 16 the armor's
(head, chest, arms, waist, legs), 17 the monster notes. Table 0 holds the rest: monsters from 87, weapon classes 221,
elements 312, maps 544, skills 752, skill trees 951. A status takes the name of the skill tree against it.

## Items, skills, combinations, shops and the farm

**Items.** 669 records of 20 bytes: u8 type +1 (1 used in the field, 2 ammunition), u8 rarity - 1 +2, u8 carry limit +3, u8
icon +5, u8 colour +6, u32 buy price +12, u32 sell price +16.

**Icons.** Image 0 of the TMH container 4959 (256x256, 4 bits a pixel, swizzled). A sprite is u16 u, v, width, height; an
item's is its icon + 74 (24 pixels), multiplied by its colour. A weapon's icon is its class's sprite in its rarity's colour.
Image 1 of the same container (256x256, 8 bits a pixel) has the monsters' icons, 51x42, five to a row; the 20th is the question
mark. Which monster each is was told by its picture, next to Freedom 2's (docs/28): 26 monsters have one. The page shows a
subspecies with its species' icon.

**Skills.** 16 bytes per tree up to a tree 0xFFFF: u16 tree, then six pairs of s8 points and u8 skill, from the fewest points
up. The points differ from tree to tree (10, 15 and 25 are usual). A skill repeated at more points is listed once.

**Combinations.** The Combo List (124 pairs of u16), an index per item (u8 count, u8 first) and records of 8 bytes: u16 other
item, u16 result, u8 rate class, u8 quantity class. The function at 0x0884DBE4 adds 5 to the rate of a combination that is
already in the list: the wiki shows that rate, as the game's list does. A quantity class is the least, then the chance of it,
of one more... until 100.

**Shops.** In `lobby_task.ovl` (file 72, at 0x098D5D00), lists of u32 item ids up to a 0xFFFF. `store` and `books` have one
list per stage of progress (five); `store_87` is what the first sells in area 87; `peddler` has four lists, one drawn at
random (0x098EE250).

**Farm.** In `game_sub.ovl` (file 77, at 0x09A5B980). Mining: per stage three lists of 50 bytes, u16 percent, u16 item, up to
a percent 0xFFFF. Insects: per stage, 6 bytes: u16 item, then a u8 percent per state. Fishing, fields and planted seeds: u16
item, u16 percent, up to an item 0. Only the items are listed.

## Equipment

| | Weapon (20 bytes) | Armor (28) |
|---|---|---|
| model (u8) | +0 | |
| male, female, blademaster, gunner (bits) | | +2 |
| rarity - 1 (u8) | +1 | +3 |
| price (u32) | +4 | +4 |
| attack (u16) | +8 | |
| defense (u8) | +10 | +8 |
| fire, water, thunder, dragon | +11, value / 10 | +9, s8 |
| poison, paralysis, sleep | +15, value / 10 | |
| skills | | +16, six pairs of u8 tree and s8 points |

- 439 blades and 96 guns, then 297, 282, 276, 254 and 253 pieces of armor, back to back. A weapon's class is its model's; the
  shown attack is the true one times its class's percentage. Descriptions go by the piece's id.
- Blades: +2 the sharpness bar of their class (u16[6]: where each colour ends) and +3 its level (150 + 50 per level).
- 45 blade ids repeat a weapon of their class, name and record. The game's upgrades use them, as other parents of the same
  weapon: the wiki has each weapon once, and their links go to it.
- Recipes: 24 bytes, up to a kind 0xFF: u8 kind (0 legs, 1 head, 2 chest, 3 arms, 4 waist, 5 blade, 6 gun), u8, u16 id, four
  pairs of u16 item and quantity, u32. Ten with the id 999 are not a piece's and are skipped.
- Upgrades: 24 bytes per blade: the three materials it is made with, then six blades it becomes.

## Quests

- Lists: files 4950 to 4958, one per level; u32 offsets up to a 0 to 0x20-byte headers: u8 level +2, u32 fee +4, u32 reward
  +8, u32 time +0x10 (30 a second), u32 map +0x14, u32 texts +0x18 (five languages in the menu's order: name, goal, reward,
  description), u16 id +0x1E. An id listed again is read once.
- Key quests: the header has no flag. The executable has two tables of five pointers, one per level, to u16 ids up to a 0: the
  hall's (`mh_wiki_key_quests_hall`) and the village's. lobby_task's function at 0x098FC138 answers whether all of a level's
  are done.
- Data: files 4703 to 4949, one per quest, not encrypted. Offsets: the quest's header +0, rewards +0xC, large monsters +0x18,
  gathering +0x20; +0x36 is its column. The 50 training quests and quest 30001 are in no list: their text comes from here.
  Quest 3008 has two files with the same contents.
- Rewards: 8 bytes, u16 condition and the list's offset at +4, up to a 0xFFFF; lists of u16 percent, u16 item, u16 quantity.
  Condition 0x8000 is the quest's own. The others are read by the function at 0x0885E184, against flags the monsters set as
  they are hurt (0x0885ACC4): 1 to 10, 16 to 20 and 36 to 46 are broken parts, 11 to 15 damage done to Fatalis.
- Monsters: waves of 16 bytes, their records (0x3C bytes, u16 monster first) at +12.
- Gathering: a table of offsets by area to points of 24 bytes, up to one at x = -1.0; +16 is a list's number (its top bit is a
  flag). A file has the areas of every map: the map's own come from the list at 0x09AD0A70. Village and first Guild quests
  count as low rank. A training or treasure quest's points are left out.

## Drops

In `game_sub.ovl`: six columns, each a u32 pointer per monster to its carves (12 bytes, the first u16 a list's number), and
672 lists of u16 percent, u16 item. The first record is the body's, the second the tail's; Kelbi's second is another
animal's and is left out. Item 0xFFFF is nothing.

| Column | Quests |
|---|---|
| 0 | the village's, the Guild's levels 1 to 3 |
| 1 | the Guild's levels 4 and 5 |
| 2 | the Guild's levels 6 to 8 |
| 3 | training, and village quest 10506 |
| 4 | quest 30001 only |
| 5 | the treasure hunts (4001 to 4005) |

## How it was checked

- Every material, reward, carve, gathered item, stock and farm item exists; every upgrade goes to a weapon; every armor skill
  is a tree and every tree's skill has a name. Every listed quest has its data and every monster of a quest is named.
- Every carve and gathering list adds up to 100%, and 513 of the 515 reward lists. The own rewards of quests 2212 and 10109
  add up to 101 and 96 in the game's data; they are shown as they are.
- The 124 combinations each have one record. Icons and colours were looked at against their items.
- The addresses of the region map were run through the program's own `extract_wiki`: the same file as with the test program.

## Not there yet

- The other releases and Freedom DX.
- Bowgun ammunition, recoil and reload; the price of an upgrade; a recipe's last field and second
  byte; +18 and +19 of a weapon, +13 of an armor piece.
- The carves of Fatalis, Lao-Shan Lung, the Felynes and the second Basarios: they have no record in the columns.
- Names for the broken parts, and the quest rewards under a condition that is not named above.
- The game's own table from a monster to its icon; quest targets as numbers (the goal's text says them); failure conditions.
- Color variants have the same name as the common monster (the game's text has one name).
- Where area 87 is, and the peddler's prices.
