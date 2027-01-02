# 25 — Game wiki: 4 Ultimate's data

Where the wiki (`17-wiki.md`) finds 4 Ultimate's data in the player's cartridge, how each table is laid out, how it was
found and checked, and what is missing. Mapped on 2026-12-28 on the European release (CTR-P-BFGP), 1.0; the other
releases on 2026-12-29 (below). Addresses and layouts only: the data stays in the player's copy.

`mhf_3ds_play <image> --extract-wiki <file>` reads the cartridge's own executable and archives (never the update's or a
mod's) and writes the file `17-wiki.md` describes, with the differences below. The reader is `games/mh4u/wiki/`: `source`
(archives, texts), `texture`, and a section each for `items`, `equipment` and `quests`, each with its addresses in its
header. An executable of another release has no wiki: exit code 3.

## The releases

`wiki.cpp` tells the release by the size of the executable's code, as `addresses.hpp` does. The addresses in the rest of
this file are the European 1.0's.

| Release | Tables | Texts |
|---|---|---|
| Europe, 1.0 and 1.1 | the same addresses; the icon colours' initialiser moves, and in 1.1 where it puts them | English, French, German, Spanish, Italian |
| North America, 1.0 and 1.1 | as Europe | the same files as Europe's |
| Japan, Monster Hunter 4G Rev 1 | 0x29000 to 0x2F000 back | Japanese |

1.1 is for a copy that already has the update inside: a cartridge with the update added in the launcher is read as the
cartridge it is. 4G's first print (Rev 0) is not mapped: no copy to read.

The tables were found by the European ones' bytes in the other executables. In 4G those whose records differ, or that
are pointers alone, were placed by the tables around them, then checked record by record. What 4G has of its own:

- Its files have no language folder: `/data/core_common.arc`, `lyt\...`, `msg\itemName_jpn`; the quests and maps are in
  `/data` too. A quest file still points to five languages, all of them the same Japanese texts (`Language::only`).
- The dual blades' upgrade table has 215 records and the hunting horns' 170 (214 and 171 in the others).
- Messages 544 to 559 of `msg\common\Menu`, which name the elements in the other languages, say more ("poison phial
  boost"), so the short ones are used: 327 to 331 and 332 to 335.
- Three forms have names of their own (Savage Deviljho, Furious Rajang) or none (Raging Brachydios), so their species
  is given by number (`QuestTables::forms`).
- What the Japanese text calls its unused records: "dummy" in Latin letters or in katakana, and for a quest full-width
  question marks, "for the gallery" and "level quest".

**Checks** (2026-12-29, read from the owner's cartridges and update files). North America 1.0 and both 1.1 give the same
file as Europe 1.0, but for the product code. 4G's has the same skills, decorations, combinations, shops, monsters,
drops, quests, rewards and gathering. Beyond them it has its collaborations, which the others name "dummy": 25 items, 44
weapons and 49 armor pieces more, and 3 weapons and 32 armor pieces that are others in the West (the other way round, the
horn 170 is only in the West). Every item, skill tree and upgrade link it names exists; all its drop lists add up to 100.

## Archives and texts

- An archive (`.arc`): "ARC\0", u16 version (0x13), u16 count, u32 0, then 80-byte entries: name (64 bytes), u32 type (a hash
  of the engine's class), packed size, size (its 3 high bits are flags) and offset. Resources are zlib streams.
- A text resource (`lmd`, type 0x62440501): messages, commands and texts, in three tables (their counts at +8, +12, +16,
  their offsets at +20, +24, +28). A message is u32 hash and u32 whose low 22 bits are its first command; a command 16
  bytes, u32 code and u32 argument first: 1 appends a text (UTF-16), 22 ends the message, the others are colours,
  icons and pauses. The game asks for messages, not texts: their number is the same in the five languages in all 1830
  files, the texts' is not.

## Items, skills, decorations, combinations and shops

Read by `games/mh4u/wiki/items.cpp` from the executable of the European 1.0 release (`items.hpp` has the addresses) and
the texts of `core_common.arc`. All addresses are guest addresses.

**Items.** 0x00F029E4, 1937 records of 20 bytes, by item id: u8 type (1 ammunition, 3 decoration, 4 coating), u8
rarity - 1, u8 flags (0x40 no carry limit, 0x20 used in combinations, 0x10 appraised, 8 used in the field, 4 eaten, 2
supply item, 1 account item), u8 carry limit, u8 icon, u8 colour, u16 sort order, u16 0, u16 decoration index, u32 sell
price, u32 buy price. The code that reads them: 0x005E53B0 (flags), 0x005E53CC (colour), 0x005E5424 (ammunition),
0x005E53F0 (coating), 0x005E5440 (carry limit), 0x009E6D34 (buy price). `type` in the file is 2 for game type 1, 4 for
type 4, else 1 when flag 8 is set, else 0. An item without a limit has no `maxCarry`. Texts: `msg\itemName` and
`msg\itemExp`, by item id.

An item is left out when its English description is "Invalid Message" or starts with "dummy" (whatever the case), which
is how the game marks the ones it does not use, and the last one, "(None)", which the shop's code (0x009E6D74) treats
like item 0. That leaves 1890.

**Item icons.** The sheet is the texture `lyt\common\texture\cmn_icon_GSM_NOMIP` (256x512, grey with alpha). Icon n is
the 24-pixel square at (n % 10 * 24, 208 + n / 10 * 24), from the drawing code at 0x00C0D778. The game multiplies it by
one of 14 colours at 0x0108A1AC. These are not in the executable's data: a static initialiser builds them (0x00D5A364 to
0x00D5A640), straight-line code of moves, logic and stores. The reader runs those few instructions and refuses any
other. The sheet written has 354 squares.

**Textures** (`texture.cpp`). "TEX\0", u32 version, u32 sizes (6 bits of level count, 13 of width, 13 of height), u8
image count, u8 format, then the levels' offsets. Formats 1 RGBA4, 2 RGB5A1, 3 RGBA8, 4 RGB565, 11 ETC1, 12 ETC1 with
alpha, 14 A4, 15 L4, 16 LA4, 17 RGB8, in 8x8 tiles of Morton order. Formats 1, 2, 12 and 16 were checked by eye on the
game's textures; the others only with synthetic pixels. Format 7 is not read.

**Skills.** 0x00F5DFF0, records of 30 bytes up to a tree 0xFFFF: u16 tree, then seven of s8 points, u8 0, u16 skill (0
none), at -20, -15, -10, +10, +15, +20 and +25 (one tree has +30). Trees 2 to 144; tree 1 (the chest's points once more)
has no record. The file keeps each skill once, at the total nearest zero that gives it, and the skills some tree gives:
one skill with a text, 76, is given by none. Texts: `msg\skillType`, `skillTypeExp`, `skillName`, `skillExp`.

**Decorations.** 0x00F578D4, 8 bytes by the index in the item's record (1 to 289): u16 item, u8 slots, u8 tree, s8
points, u8 tree (0 none), s8 points, u8 0. Recipes: 0x00F5530C, 238 records of 24 bytes: u8, u8, u16 decoration, four of
u16 item and u16 quantity, four bytes not understood. 202 decorations have a recipe, 36 of them two (`create`); the 87
others have none in this table.

**Combinations.** Groups by first item at 0x00F2C212 (68 of u16 item, u8 count, u8 first), their records at 0x00F2BCD2
(168 of u16 second item, u16 result, u8 base rate, u8 kind of quantity, u8 bit in the player's list, u8 flags of the
skills that help). Base rates: 0x00F2BC86, s8. Quantities: 0x00F2BCBC, u8 largest number per kind, and 0x00F2BC90, a
pointer per kind to u8 smallest number and the chance of each. 0x00F2C322 lists the 168 pairs in the order the menu
shows (`number`). Code: 0x00641768, 0x00641990, 0x00641D68. The books' bonuses (0x00F2BC80) are not in the file.

**Shops.** 0x009E6B90 picks the list by the number of the character the player talks to, the number of its `npcNNN.arc`
and `msg\npc\NpcNNN` text. Records of u16 item, u16 condition, u16 kind, up to item 0. With kind 0 the condition is a
step of the story (0x009DFF18: each needs a flag of its own, from tables at 0x009E001C); with kind 1 it is a flag number.

| Shop | List | Characters |
| --- | --- | --- |
| `village` | 0x00F0D6FC, 108 items | 11, 21, 31, 41, 90 (one list for all the towns) |
| `guild` | 0x00F0D98A, 109 | 51; its text calls it the Guild Store |
| `elder_hall` | 0x00F0DC1E, 123 | 98; its text calls it the Elder Hall Guild Store |
| `merchant` | six lists of 8 from 0x00F0DF86 | 6, 74; one at a time, at random (0x00A888B8) |

A stage of `stock` is a condition the list names, in ascending order, with all the items up to it. That the steps come
in that order is read from their numbers, not from the code. The items with a flag of their own are in `special`: what
sets each flag was not established. The merchant's fifth list is only
drawn when 0x00C1D218 accepts 95, the sixth when flag 0x842 is set; neither was identified. Prices are the buy price; the half-price days (0x00A56168) and a x1.2 (0x009E6D2C)
are not in the file.

## Weapons and armor

`games/mh4u/wiki/equipment.{hpp,cpp}`. Addresses are guest addresses of the European executable, 1.0 (mapped
2026-12-28); the record layouts are in the reader. Texts are in `core_common.arc`.

**Numbering.** The game numbers a piece of equipment by a type and an index in the type's own tables: 1 body, 2 arms,
3 waist, 4 legs, 5 head, 6 talisman, then the weapon classes from 7: great sword, sword and shield, hammer, lance, light
bowgun, heavy bowgun, long sword, switch axe, gunlance, bow, dual blades, hunting horn, insect glaive, charge blade.
Their text tables, in that order: `Lsword`, `Sword`, `Hammer`, `Lance`, `Light`, `Heavy`, `Lsword2`, `Axe`, `Lance2`, `Bow`,
`Wsword`, `Hammer2`, `Rod`, `Gaxe` (`...Name`, `...Exp`), and `Body`, `Arm`, `Waist`, `Leg`, `Head`. The class names are
messages 43 to 56 of `msg\common\Common`, in the same order. The file keeps Freedom Unite's class numbers for the classes
both games have; a weapon's id is class * 1000 + index, since an index is only unique in its class.

**Descriptions.** 0x00DF4FE4: 20 pointers (armor slots, talismans, weapon classes) to u16 lists, one entry per name: the
description's message in the `Exp` table. The highest entry of each list is the last message of its table.

**Blades.** 0x00F58868: a pointer per weapon class (0 for the bowguns and the bow) to 24-byte records: model u16,
sharpness bar u8, sharpness level u8, price u32 (+4), raw attack s16 (+8), defense u8 (+0xA), affinity s8 (+0xB), element
type and value (+0xC), status type and value (+0xE), slots (+0x10), a byte that depends on the class (+0x11), rarity - 1
(+0x13), sort order u16 (+0x14), flags (+0x16, 0x80 a relic).

**Bowguns and bows.** 0x00F588A0: the same pointers, to 40-byte records: rarity - 1 (+4), price u32 (+8), raw attack u16
(+0xC), defense (+0xE), slots (+0x10), affinity (+0x11), a bow's element and status (+0x12, +0x14), flags (+0x1C).

Both were read off the game's own getters (stats 0x002F16A8, rarity 0x002F1160, slots 0x002F5B00, element 0x002F8120,
status 0x002F8254, relic 0x002F3D54, price 0x002F1418).

- Attack: raw * multiplier / 100, as the equipment page shows it (0x0026E20C). The multipliers are at 0x00ED24A0 (u32,
  hundredths), found by class through the bytes at 0x00F5F2FC + type. A raw 60 great sword shows 288.
- Element and status: 1 fire, 2 water, 3 thunder, 4 dragon, 5 ice; 1 poison, 2 paralysis, 3 sleep, 4 blast. The value is
  in tens (0x00280180 multiplies by 10). A negative one needs the Awaken skill: the file has the positive value and
  `"awaken": true`. A bowgun has neither (its getter only knows the bow).
- Price: what the smithy asks. The upgrade screen compares it with the player's money (0x00A4ADE0).
- Sharpness: 0x00F581E4, 14 bytes a bar, as Freedom Unite's (the end of each of the 7 colours, cut at 150 + 50 per level;
  Sharpness +1 adds a level, 6 at most; 0x002735A0). 119 bars.
- The byte at +0x11: a gunlance's shelling (type = v % 3, by the messages at 0x00ED2694; level = v / 3 + 1), a switch
  axe's phial (messages at 0x00ED26A0), a charge blade's (0x00ED2480). A hunting horn's is its notes (3 bytes a set at
  0x00F31DA4); the names of the notes were not found and the file does not have them.

**Armor.** 0x00F588DC: 5 pointers (body, arms, waist, legs, head) to 40-byte records: male and female models, flags (+4: 1
male, 2 female, 4 blademaster, 8 gunner), rarity - 1 (+5), flags (+6: 0x80 and 0x40 relics), defense (+7), price u32
(+8), resistances s8 (+0xC: fire, water, thunder, dragon, ice), slots (+0x11), five pairs of skill tree and points
(+0x1E). The defense is the piece's before any armor sphere.

**Recipes.** 0x00F400FC (armor, 3039) and 0x00F51DFC (weapons, 565), read by 0x002F1FDC: 24-byte records up to a type of
0xFF: type u8, a flag, index u16, four pairs of item and quantity (u16), a u32 (1 with the flag, 2 without; its
meaning was not looked for). Every index is in its table, and no piece has two recipes.

**Upgrades.** 0x00F56974: a pointer per weapon class (0 for the glaive) to 24-byte records by weapon index: the four
materials to make this weapon from the one before, then the four weapons it can become. The counts are constants of the
function that reads them (0x002F1210). The insect glaives' are at 0x00F569AC, 135 records of 12 bytes: two materials, one
next weapon, and a byte the smithy compares with a level (0x00A599A4; the kinsect's, it seems), which the file does not
have.

**Left out.** Index 0 ("None"); the records whose English name is "dummy", with a number or not; the relics
(excavated equipment), whose values are drawn for each piece found: their records only stand for them.

**Icons.** `eng\lyt\common\texture\cmn_icon_GSM_NOMIP`, 256x512: the large icons are 24-pixel squares, 10 a row from y =
208 (0x00C11138). A type's icon is the byte at 0x00FB8110 + type, tinted with the colour of its rarity, 3 bytes each at
0x00E063F6 (0x00C0DAD0), rarities 1 to 10.

**Checks** (2026-12-28, European cartridge): 2308 weapons and 3074 armor pieces; every item id is in the item table and
every skill tree in its own; every upgrade link goes both ways, stays in its class, has materials and no cycle; no upgrade
lowers the rarity; the 14 icons, looked at, are the 14 classes'. A few recipes, elements and skills of each kind were
compared with the names and descriptions (Khezu, Teostra, Rajang and Rathalos great swords, Kirin and Rathalos armor).
46 weapons and 35 armor pieces have a name and values but no recipe and no weapon before them (rusted and worn weapons
among them). They are in the file, without a source.

## Monsters, drops, quests and gathering

European 1.0 (CTR-P-BFGP); addresses are guest addresses (the executable is loaded at `0x00100000`). The reader is
`games/mh4u/wiki/quests.cpp`, the addresses `quests.hpp`. Monster ids go from 0 to 122; 0 ("No enemy"), 81, 84 to 87
(rocks) and 104 (a dummy) are no monsters.

### Monsters

- **Texts**: `msg\emName` and `msg\emExp` in `core_common.arc`, by monster id. 25 monsters (other forms of one with
  notes) have a placeholder instead of notes; it is left out.
- **Icon**: `0x00E06698`, a byte by monster id: the icon's number, 127 for none, 0 the question mark (the Fatalis forms
  and Gogmazios). Read at `0xC0DB60` and `0xC0E1B0`. Checked against the icons the quest files name: all 367 quests with
  one target agree. The sheet is `eng\lyt\common\texture\cmn_micon_BM_MQ_NOMIP` (512 x 512), 36-pixel cells, seven a
  row; icons below 98 are in its left half, those from 99 on from x = 256 (`0xC0E25C`).
- **Kind, and whether it can be captured**: the Hunter's Notes' list, `0x00DF35B0`, 91 records of 8 bytes: monster id
  (u8), kind (u8), size (u8), 0, picture (u16), slain only (u8), no size record (u8). The kind's name is message 22 + kind
  of `msg\common\HunterNote`; the code at `0x622894` reads it, and hides monster 28's. A monster without a record
  takes that of the one it shares its name with. "Slain only" was checked with the quests: every quest that asks for a
  capture is for a monster without it, and no monster with it is in one.

### Capture and part rewards

`0x00F384D0` (u32 by monster id, `0xFFFFFFFF` none) is the index of a monster's first pointer in `0x00F386C0` (1380
pointers), four a row: unused, low, high, G rank (function `0x68E974`, the rank from `0x6BBED4`). Its rows run to the
next index in use; a row is a part. A list is {u16 percent, u16 item, u16 quantity} up to `0xFFFF`; an unused one is a
single entry of zeroes. All 685 lists shown add up to 100.

- Row 0 is the capture for a monster that can be captured, else a part. Raging Brachydios (98) is not in the notes, so
  its row 0 is left out.
- Row 1 is what a frenzied or apex monster gives, when all its items are frenzy or apex ones (688 to 690, 1645 to 1647).
- The part numbers are those of the sub-quests that ask to break a part (below). Their text names 122 of the parts.
- Draws (`0xABF06C`): a capture gives two and a third at 22 in 32, a break one. Hunter skills change them (not shown).

### Carves and shiny drops

- `0x01003BEC` (pointer by monster id): carving points of 16 bytes, {u16 list, u16 carves, f32 radius, ...}, up to the
  next pointer in use (the last end at `0x01004ACC`). Lists below 460 are bodies, 460 to 643 severed tails.
- `0x01002A5C`: pointers to the lists, at list + rank (1 low, 2 high, 3 G; 0 none). A list is {u8 percent, u8 quantity,
  u16 item} up to `0xFFFF` (function `0x6844EC`). All add up to 100.
- `0x01003DDC` (u16 by monster id, `0xFFFF` none): the list of its shiny drops, in the same pointers.

### Quests

`/loc/data/quest00.arc` and `quest01.arc`, type `0x1BBFD18E`: 508 files, 500 quests (eight are in both, the same bytes).
29 have no name or "???" and are left out: 471 remain. No event quest is on the cartridge.

| Offset | Field |
|---|---|
| +0x00 | pointer to the description, D |
| +0x1C, +0x20, +0x24 | main, additional and sub-quest rewards: {u32 kind, u32 list} up to kind `0xFFFF` |
| +0x28 | large monsters: a pointer per wave up to 0, to 40-byte records {u32 monster, u32 count, ...} up to `0xFFFFFFFF` |
| +0x30 | intruders: {u32 percent, a 40-byte record} up to `0xFFFF` |
| +0x89 | gathering points of the map: 0 tutorial, 1 low, 2 high, 3 G, 4 arena (`0x69D5C4`) |
| +0x8A | rank of the rewards: 1 low, 2 high, 3 G (`0x6BBED4`) |
| D+0x04, +0x08, +0x14 | fee, reward, minutes (u32) |
| D+0x1C | pointer to five languages (English, French, Spanish, German, Italian), each seven UTF-16 texts: name, goal, failure, description, main monsters, client, sub-quest |
| D+0x20, +0x22, +0x24 | number (u16), stars (u16), map (u8; `msg\common\mapName`) |
| D+0x2C | two objectives {u32 type, u16 id, u16 count}: bit 0 of the type a monster, 2 an item |
| D+0x3C | the sub-quest, the same; type 0x204: break part `count` of monster `id` |

- A reward list is as a part's. Kind 4 is for a quest that ends with its monster repelled (`0xAAE958`; all 26 have such a
  goal). The sub-quest's list is shown when it is not the main one.
- The groups come from the number: below 100 training, below 10000 the caravan, below 10800 the Gathering Hall, below
  20000 the Elder Hall (8 to 10 stars in the file, "G1" to "G3" in the game), 20001 to 22006 the arena, 45000 on expeditions.
- Checked: every monster, item and map is in range, all lists add up to 100, and all but one quest's intruders do; texts,
  fee, time, map and main rewards of the 471 quests compared with a second reader written apart (Python): no difference.

### Gathering

`/loc/data/mNN.arc` by map, `stage\mNNd\mNNd` and a suffix for the rank ("" low, `_high`, `_g`, `_arena`; built at
`0x5BAA68`, which reads map 21 as map 14):

- Type `0x25FD693F`, the lists. Two groups: {offset, count} pairs at 0x24 (their number at +0x10) and at 0x24 + the u32 at
  +0x18 (number at +0x1C), offsets from the group's start. A list is {u8 percent, u8 quantity, u16 item} up to 0xFF.
- Type `0x52776AB1`, the points (the file without a suffix when the rank has none). Areas at +0x08. From 0x34, an offset
  and a count per area of 36-byte points, each starting with its list of the first group. From 0x34 + the u32 at +0x28,
  the points placed at random: per area and slot, {u8 weight, u8 list of the second group, 4 bytes}.

Only lists a point uses count, for the ranks a quest takes to the map. Checked on the
fixed points: every list they name is in the high and G rank files, and those missing from a low rank file are the last
ones, which only the other ranks have. A few lists are named by no point.

### Not found, or left out

- The Everwood (map 13): its files (`_A` to `_H`, `_X`) are chosen by a number of the expedition (`0x6B5214`), not by rank.
- `em_data.arc`: only the parts' damage in the usual state is read (docs/17-wiki.md, "Monster weaknesses").
- `0x01003ED4`, items that fall from some parts: partly filler. `0x00FC8F38`, lists by monster and rank: purpose unknown.
- Carving points beyond bodies and tails (lists from 644).
- Forms that share a name (Rajang 45 and 112, for one): the game's text does not tell them apart.
- The key quests. Bit 13 of the description's first u32 (+0x00) looks like their flag, beside bit 12 for the urgent ones, but the
  code that reads it was not found and two published lists differ from it at four stars in the hall.
- Quests 10901 and 10902 have intruders with a count of 0 and 313 one at 0%, which are not shown; the meaning is not known.
