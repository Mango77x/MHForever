# 30 — Game wiki: Dos's data

Where the wiki (`17-wiki.md`) finds Monster Hunter 2 (Dos)'s data in the player's copy, how it was found and checked, and what
is missing. Mapped on 2026-12-30 on the Japanese release (SLPM-66280, version 1.04) and on the same disc with the English
patch 1.03. Addresses and layouts only: the data stays in the player's copy.

`mhdos --iso <copy> --extract-wiki <file>` reads the disc image and nothing else (`--exe`, which the launcher adds, is
ignored: every table is in `DATA.BIN`). The reader is `games/mhdos/wiki/`; its addresses are in `layout.hpp`, but for the
shops' (`wiki.cpp`), since this module has no `symbols.toml`. One set of addresses serves both copies: the patch changes the
text behind the pointers, not the tables. The language is told by the item names: `ja` when most of the first hundred start
with a double byte, else `en`. A disc without `SLPM_662.80` of the expected size gives exit code 3.

## The disc

- `DATA.BIN` is an AFS archive of two AFS archives (`AFS\0`, u32 count, then u32 offset and size pairs): the data, then the
  code modules. A module is loaded whole, header included: magic `0x336F574D`, u32 number, u32 address, then its sizes.
- The modules read: 0 `sub_main` at `0x2E3900` (always loaded), 3 `lobby` at `0x6AF200` (the towns), 5 `gm_sub` at
  `0x8FAE00` (quests).
- Data files are compressed one by one (unpacked by `sub_main` `0x336200`): 16-bit flags read from the top bit; 0 a 16-bit
  literal, 1 a u16 with the length in the top 5 bits and the distance in the other 11, both in 16-bit units. A length 0 is in
  the next u16, a distance 0 writes zeros, both 0 end the file. The quests' archive is not compressed.

### Text

Shift-JIS, with `~Cnn` (colour) and `~Bnn` (button) marks. No Shift-JIS conversion was found in the repository, and no
dependency was added: the disc carries a table, `/NTGUIDVD/BIN/JIS2UCS.BIN` (131072 bytes), a u16 character per JIS X 0208
code. The reader turns a Shift-JIS pair into its JIS code and looks it up. Against Windows' code page 932, 6952 characters
agree and the other 384 are not in it (duplicates and IBM's extensions among them). Nothing the file holds uses one of
those, in either copy; the reader would write U+FFFD.

## Tables in `sub_main`

| Table | Address | Record |
|---|---|---|
| Items | `0x45F110` | 921 of 24 bytes: u8 +1 type (0, 1 used in the field, 2 ammunition, 4 a coating), +2 rarity - 1, +3 most carried (255 no limit), +5 icon, +6 its colour, u32 +12 buy, +16 sell, u16 +22 decoration |
| Item names, descriptions | `0x464770`, `0x432A10` | u32 pointer per item |
| Blademaster weapons | `0x44CCA0` | 486 of 24: u16 model, u8 +2 rarity - 1, u32 +4 price, u8 +8 sharpness bar, +9 level, u16 +10 attack, u8 +12 defense, s8 +13 affinity, u8 +14 element, +15 value / 10, +16 status, +17 value / 10, +18 slots |
| Gunner weapons | `0x44FA30` | 128 of 24: the same start, u16 +8 attack, u8 +10 defense, +12 slots, s8 +13 affinity, u8 +16 and +17 a bow's element |
| Weapon names | `0x45C2E0`, `0x45CA80` | u32 pointer per weapon |
| Class of a model, class names | `0x45DF80`, `0x446030` | u8; u32 pointer |
| Attack multipliers | `0x4326C0` | u32 percent per class (`0x35D230` shows attack times this) |
| Sharpness bars | `0x45E860` | u32 pointer per class, to s16[6] per bar: where each colour ends (`0x3B2D70`) |
| Armor: head, chest, arms, waist, legs | `0x450630`, `0x452DC0`, `0x4553C0`, `0x4578F0`, `0x459E00` | 253, 243, 238, 237, 236 of 40: u8 +2 who (male, female, blademaster, gunner), +3 rarity - 1, u32 +4 price, u8 +8 defense, s8 +9 fire, water, thunder, dragon, ice, u8 +17 slots, five u8 tree and s8 points +30 |
| Armor names | `0x45CC80`, `0x45D080`, `0x45D450`, `0x45D810`, `0x45DBD0` | u32 pointer |
| Equipment descriptions | `0x4338C0` | four u32 pointers per piece, one a line: blademaster weapons, gunner weapons, armor in the order above |
| Skill trees, skills | `0x447470`, `0x447140` | 82 and 202 u32 pointers, 0 "none" |
| Skill activations | `0x44A9A0` | 16: u16 tree, six s8 points and u8 skill (three below zero, three above), up to 0xFFFF (`0x3AEF00`) |
| Decorations | `0x403DF0` | 125 of 16: u8 slots, u8 +1 what it fits, u32 +4 price, two u8 tree and s8 points +8 |
| Combinations | `0x41D2F0`, `0x41D8E0` | 189 of 8: u16 other item, u16 result, u8 rate, u8 quantity, u8 number, u8 flags; u8 count and u8 first per item |
| Combinations of three | `0x41E020`, `0x41E1A0`, `0x41E250` | 48 of the same record; u16 second item, s8 count, u8 first; u8 count and u8 first pair per item |
| Rates, least and most made | `0x41E988`, `0x41E9F0`, `0x41EA18` | u8 percent; u32 pointer, first byte; u8 |
| Monsters, maps, elements | `0x445620`, `0x446E80`, `0x446260` | u32 pointers |
| Icon colours, rarity colours | `0x430A70`; `0x43AB38`, `0x43AB10` | u32 (bytes B, G, R, A); u8 per rarity, an index in the second |

- Rarity is stored less one: `lobby` `0x7A3480` shows it with one added. That was read for equipment; items are taken to be alike.
- The kinds of equipment (`0x3B4C80`): 0 legs, 2 head, 3 chest, 4 arms, 5 waist, 6 blademaster and 7 gunner weapons.
- The weapons' and armor's skill, slot and flag fields that no code was followed for (armor +2, +17 and +30) have Freedom
  Unite's meaning, in the same order, and values that fit it in every record.
- A bar is cut at 150 hits and 50 more per level, as in Freedom Unite: that rule was not found in Dos's code.
- The trees do not all use the same points: some skills need 20, others 25. They are read, not assumed.
- Icons: data file 41, a TIM2 of 256 by 320 with 16 colours, in cells of 32 pixels; the game draws the 30 in the middle,
  multiplied by the colour. An item's icon n is in cell n + 1 (`0x34DA40`). A weapon class's is in cell n + 63, told by the
  pictures, which are in the classes' order.
- Monster icons: data file 31, a TIM2 of 256 by 256 with 256 colours, 42 pixels each, six to a row; the 32nd is the question
  mark. 34 monsters have one, told by the pictures, which are Freedom 2's too. The page shows a subspecies with its species'.

## Tables in `lobby`

| Table | Address | Record |
|---|---|---|
| Armor recipes, weapon recipes | `0x802C70`, `0x805D00` | 517 and 236 of 24: u8 kind, u8, u16 id, four u16 item and quantity, u8 not known; up to a kind 0xFF |
| Weapon upgrades | `0x807340`, `0x80A0D0` | 24 per weapon: three u16 item and quantity to make it, then four u16 weapons it becomes |
| Decoration recipes | `0x7E8AB0` | 122 of 18: u16 item, four u16 item, u8 quantity, u8 flag; up to an item 0 |
| Shops | `0x80B1A0` to `0x80C050` | lists of u16 items up to a 0 |

The shop is chosen by the shopkeeper's number (`0x7A1DD0`). Seven have stages: pairs of u32 stage and u32 list, the last stage
first; the list is that of the first stage the player has reached (`0x75E360`). That function reads stages below 89 and the
others from two different progressions, taken to be the village's and the town's. The rest have lists chosen by what the player has done.

| Shop in the file | Keeper | Lists |
|---|---|---|
| `village`, `village_market` | 7, 8 | 9 and 6 stages, all below 89 |
| `town` | 57 | 4 stages, 89 and above |
| `shop_40`, `shop_106` | 40, 106 | 3 and 2 stages |
| `shop_66`, `shop_93` | 66, 93 | one list |
| `shop_10`, `shop_11`, `shop_12`, `shop_18`, `shop_44`, `shop_45`, `shop_46`, `shop_80` | the same (12 is also 13) | 2, 3, 2, 6, 2, 2, 2 and 2 lists: not stages |

## Quests

Data file 6586 is an archive of 1974 files, six for each of 329 quests: by day in the warm season, the cold one and the
breeding one, then the same by night (`sub_main` `0x3A1600`). A file starts with u32 offsets:

| Offset | To |
|---|---|
| +0x00 | the header: u16 +4 stars, u32 +8 fee, +0xC reward, +0x1C time (1800 a minute), +0x20 map, +0x24 eight u32 texts (name, goal, two sub-quests, what clears it, failure, client, description), u16 +0x2A number, u32 +0x2C the goal's kind, u16 +0x30 its target, u16 +0x32 how many; the sub-quests' at +0x34 and +0x3C |
| +0x0C | the rewards: u8 kind, u8 flag, u16, u32 list; up to 0xFFFF. A list: u16 percent, u16 item, u16 quantity |
| +0x18 | the large monsters: 16 bytes a wave, u32 +8 to four u32 monsters |
| +0x38 | the gathering lists: u32 offsets to u16 percent and u16 item (0xFFFF nothing), up to 0xFFFF |
| +0x5C | (a byte, not an offset) the drops' column: 0 low rank, 1 high rank, 2 training |

- A reward list of kind 0 is always given, 1 needs the main goal, 2 and 3 the sub-quests (`0x3AA000`). Kinds 41 to 47 have
  conditions of their own and are left out.
- The goal's kind: bit 0 hunts a monster, 2 alone brings items. The other kinds have no `target`; the text says them.
- The six files differ in their map (16 to 25 are second numbers of the same places) and in what the areas give. The wiki
  keeps the day's map and joins what the six give.
- The groups are by number, as the module `lbguild` lists them. Their names come from the quests' titles and clients.
- One of the 329 has another layout and a number already used. The reader skips it.

## Monster drops, in `gm_sub`

| Table | Address | Record |
|---|---|---|
| Carve lists | `0x92DDA0` | u32 pointer per list: u16 percent, u16 item, up to 0xFFFF |
| Carves | `0x92E8B0` | u32 pointer per monster to 16-byte records: u16 lists[3] (by column), u16 times, float reach, four bytes |
| Shiny drops | `0x92EB10` | u32 pointer per monster to 8-byte records: u16 lists[3], two bytes |
| Reward lists | `0x930B00` | u32 pointer per list, as a quest's |
| Capture and break rewards | `0x931060` | 114 of 8: u8 monster, u8 part (0x80 the capture), u16 lists[3]; up to 0xFF |

A monster's second carve record is taken as the cut tail's when its reach is 200: that picks monsters with a tail to cut, and
most of those lists hold the tail itself. A list of one stone at 100% stands for nothing and is left out.

## How it was checked

- The tables come from the code that reads them, or from their structure and then the code, but for the fields named above.
- Both copies give the same file but for the texts, with no character missing.
- Every item, weapon, skill, tree and monster that something in the file refers to is in it, with a name.
- The 322 carve, tail and shiny lists add up to 100%. Of the 342 capture and break lists 24 do not: 21 in the training column,
  Yian Garuga's high rank capture (50%) and two of Lao-Shan Lung's (monster 50, 105%). Of the 605 quest lists 28 do not: 26 are
  training quests' (35 to 95%), the others 15025's (97%) and 25001's (62%). They are the game's numbers, kept as they are.
- Well-known records read as they should in English, and the icons and colours match their items.
- `games/mhdos/tests/test_wiki.cpp` runs the reader on synthetic modules, whole and damaged.

## Not there yet

- What Fatalis, Lao-Shan Lung and their kin give when carved: their lists are in the table, but no monster's record leads to
  them and the code that does was not found.
- Congalala's other two shiny drops: it has three records, the file has the first.
- Which gathering lists a rank uses. Where a map has both, low and high rank quests gave the same items, so the file has one
  place per map, with the rank `all`. Fishing (+0x3C) is not read.
- What is only there in a season, or by day or night.
- The names of breakable parts, the reward draws, horn notes, a gunlance's shelling, bowgun ammunition, a bow's charges and
  coatings.
- Ten weapon recipes, numbered 901 and above, make something outside the weapon tables: left out.
- That a combination needs the alchemy skill or item 6 (flag 1 of its record), the farm, and the game's own table from a
  monster to its icon.
- The shopkeepers' names.
