# 17 — Game wiki

The launcher's Wiki page shows the game's own data: items, weapons, armor, skills, decorations, combinations,
monsters and quests, in every language the disc has. Nothing comes with MHForever or is downloaded (CONTRIBUTING.md):
the data is read from the player's own copy, on their machine.

This page covers Freedom Unite and the shared format. For the others see [4 Ultimate](25-wiki-mh4u.md),
[3 Ultimate](26-wiki-mh3u.md), [Portable 3rd](27-wiki-mhp3.md), [Freedom 2](28-wiki-mhf2.md), [Freedom](29-wiki-mhf1.md) and
[Dos](30-wiki-mhdos.md).

## How it gets there

1. The player adds their copy in the Library, as for playing. When the copy is verified, the launcher starts the
   game program in a mode that exits at once: `mhfu --iso <copy> --exe <executable> --extract-wiki <file>`.
2. That mode (`games/mhfu/host/main.cpp`, `extract_wiki`) reads the tables from the decrypted executable and the text
   and quest files from `DATA.BIN`, and writes one JSON file: `<launcher data>/wiki/<disc id>.json`. It writes to a
   `.part` file first and renames it, so a half-written file is never read. Its output goes to
   `wiki/<disc id>.log`. For a 3DS game the program is `mhf_3ds_play <image> --extract-wiki <file>`, which needs neither the
   recompiled code nor a window. Copies are read one at a time; the others wait their turn.
3. The Wiki page asks for it (`mhf_getWiki`). When the file is missing, or written by an older layout, the extraction
   starts again and a `wiki` event says when it is done (`ready`, `failed`, or `unavailable`). "Read again"
   (`mhf_rebuildWiki`) deletes the file and reads it again.

No step for the player: the page fills in on its own a few seconds after the copy is added (or the first time the
page is opened, for copies added before).

## Where the data is

- `games/mhfu/wiki/wiki_extract.{hpp,cpp}`: the reader. It knows the layout of each record (sizes, fields); it knows
  no address. It is tested with synthetic data (`games/mhfu/tests/test_wiki.cpp`).
- `games/mhfu/regions/<disc>/symbols.toml`, `mh_wiki_*`: where each table is in that release's executable, and which
  `DATA.BIN` files hold the menu texts (one per language) and the quests. A release without these entries has no wiki:
  the program exits with code 3 and the page says so.
- Text indices (item names at table 1 of the menu text, and so on) are the same in every release so far and stay in
  the reader.

## The releases

Every Freedom Unite release has a wiki. The European one was mapped first; the others' tables were found by their
contents (2026-12-08): runs of the European table's bytes near each address, searched in the other executable or
overlay, each hit a vote for where the table is. The tables that are pointers alone (the carve lists) were placed by
the tables around them and checked by following each pointer to the same records.

| Release | Executable | Overlays | Menu text | Quests |
|---|---|---|---|---|
| Europe (ULES01213) | | | DATA.BIN 19 to 23: English, French, German, Italian, Spanish | 4791 to 5354 |
| North America (ULUS10391) | 0x120 further | 0x100 further | the same files as Europe's | the same |
| Japan (ULJM05500) | 0x2AB8 to 0x4E60 back | 0x4C80 to 0x52C8 back | DATA.BIN 15, Japanese | 4759 to 5322 |
| FUComplete (ULJM05500-FUC) | as Japan | as Japan | DATA.BIN 15, English | as Japan |

The Japanese menu text and its translation by FUComplete have one language, and a quest one text block, the first
(`mh_wiki_quest_one_language`). The data match the European release's (items, weapons, armor, skills, drops, shops,
the farm, gathering) but for the Japanese release's own: 21 more weapons and 39 more armor pieces (collaborations the
Western releases name "dummy") and an additional reward list in 11 quests. The Japanese text writes a gallery note's
header in full-width brackets and colon, has no spaces in a subspecies' name (its species' name, then "subspecies"),
writes "NO DATA" in full-width letters and names five ids that are not monsters (the Veggie Elder, the cat cart, a
rock, an unnamed one and Treshi), which the reader leaves out.

## Item icons

Each item is shown with its icon as the game draws it. The game keeps one grey atlas of item icons (the first image of
the TMH container `mh_wiki_item_icon_file`, 256x256, 8-bit indexed, swizzled; the same atlas the gathering assistance
reads) and draws an item's icon multiplied by one of eleven colours (`mh_wiki_item_icon_colors`, R, G, B and a byte
that is always 1). An item's record gives its icon (byte 5) and its colour (byte 6). The icons are 24-pixel squares, 8
a row; the atlas's first square is empty and icon n is square n + 1 (found 2026-12-07 by laying the items over the
atlas: Potion, Raw Meat, Herb, ores, Map and others, and the pickaxe and bug net the gathering assistance already uses).

The extraction tints each (icon, colour) pair the items use once, puts them in one PNG sheet (16 squares a row) and
writes it into the file as a `data:` URL; each item gets `iconSprite`, its square. The PNG is encoded by the game
program (`textures::encode_png`, stb), so the reader itself stays without dependencies. When the atlas cannot be read
the file has no icons and the page shows the names alone.

The game draws icon n with the sprite `mh_wiki_item_icon_sprites[n]` (0x0893AACC, a u16 per icon, found
2026-12-08), a square of `mh_wiki_sprites`: icons 0 to 38 are squares 1 to 39 of the first image, the others squares
of the second image (43, the decorations, is its jewel; 51 the empty bottle, 52 the shells, 54 the heavenly scales,
55 the armor spheres). Squares 40 and on of the first image are weapon and armor icons. Without the table the
extraction falls back to the first image's squares.

An item's record also gives its type (byte 1: 1 an item used in the field, 2 ammunition, 4 a coating, 0 the others),
written as `type`. The launcher sorts the items into families from it, and the others by their icon (the game draws
each family with one icon: bones, ores, scales, decorations...).

## Weapon icons and rarity colours

The smithy and the item box draw a weapon with its class's icon in its rarity's colour (found 2026-12-08 by following
the menu's drawing code). The menu sprites are a table of 12 bytes each (`mh_wiki_sprites`: u16 u, v, width, height and
texture, the texture 0x8000 + n being image n of the icon container); `mh_wiki_weapon_class_sprites` gives each weapon
class's sprite, 24-pixel squares in images 0 (great sword to light bowgun) and 1 (long sword, hunting horn, gunlance,
bow). The colour comes from the weapon's rarity byte (record byte 2, 0-9, shown as rarity 1-10): `mh_wiki_rarity_colors`
gives its index in `mh_wiki_rarity_palette` (R, G, B, 0); the ten bytes after it are the dark shadows behind the names.

The extraction writes `rarityColors` (ten `#rrggbb`, by rarity - 1) and a sheet `weaponIcons` of every class (rows) in
every rarity (columns, ten a row); each weapon gets `iconSprite`, its square (class * 10 + rarity - 1). The launcher
shows the weapons of each class as their upgrade trees, laid out on an open canvas: a column per upgrade step, lines
from each weapon to the ones it upgrades into. The canvas goes down to the bottom of the window and has the whole width
until a weapon is selected, whose details then open beside it. The button in its corner puts it full screen: over the
whole launcher window, with the weapon type and the search above it. The button, Escape or B leaves it.

## Shops and the Pokke Farm

Each item has its own page in the launcher, opened from its name wherever it shows (the items, the combinations, a
weapon's materials): its icon, description and prices, the shops that sell it and where it is found. Both come from
the overlays, read from `DATA.BIN` like the rest (`mh_wiki_lobby_overlay_*`, `mh_wiki_farm_overlay_*`: the file and
the address its first byte is loaded at, as `overlays.toml` lists them).

- Shops (lobby_task.ovl, found 2026-12-08: 0x09A7FC50 picks the shop by its place and each shop's selector a stage
  from the player's progress). A shop is a table of u32 pointers, one per stage, each to u16 item ids ending in 0xFFFF:
  the village store (`mh_wiki_shop_village`, 8 stages), the guild store (`mh_wiki_shop_guild`, 9), the Pokke Points
  shop (`mh_wiki_shop_pokke_points`, 8) and Granny (`mh_wiki_shop_granny`), whose five lists are not stages but the
  stock of the day, drawn at random. The game's text names none of them: the launcher does. Prices are the item's buy
  price; Granny halves it on her 4th and 5th stocks (lobby_task 0x09A7FCD8). The Pokke Points shop's prices are not
  in the shop's code (its selector, 0x09A80440, is only reached from a function nothing calls): the launcher shows the
  buy price in points, marked as probable.
- The Pokke Farm (game_sub.ovl): the Mining Point (0x09C296A8) and the Insect Thicket (0x09C29B48) each draw from a
  table per stage of progress, chosen by the same quest flags (6 stages for the Mining Point, 5 for the Insect
  Thicket); the farm's own level then picks a column of weights. Records are u16 item, u8 quantity, then the weights
  (3 bytes for the Mining Point, 6 and a zero for the Insect Thicket), up to an item 0. The file keeps, per stage, the
  items with a chance in any column.
- The fishing pier (0x09C29E40, `mh_wiki_farm_fishing`) and the fields (0x09C28DB8): records of u16 item, u8 weight,
  u8 quantity up to an item 0. Every harvest draws from `mh_wiki_farm_field`; a field planted with a Red, Green or
  Yellow Seed also draws from that seed's table (`mh_wiki_farm_seed_*`). Planting anything else (a Huskberry, a
  Needleberry) gives copies of it.
- Trenya's boat (0x09C2AC10, `mh_wiki_farm_trenya`): 20 u32 pointers per destination (Snowy Mountains, Jungle,
  Desert, Swamp, Forest and Hills, Volcano, Great Forest), each to records of u16 item, u8 quantity, u8 weight up to
  an item 0. A trip of kind k (five kinds) draws from its base tier 4k + 1 plus -1, 0, 1 or 2, weighted by the number
  of the voyage: tiers 4k to 4k + 3. The file keeps, per destination and kind, the items of those four tiers.
- Not found: the Mushroom Tree, the bee hives and what gives the Dark Piece and Dark Stone.

`"shops":[{"id":"village","stock":[[ids of stage 1],...]},...]`,
`"farm":{"mining":[[...]],"bugs":[[...]],"fishing":[...],"fields":{"any":[...],"seeds":[{"seed":194,"items":[...]}]},
"trenya":[[[ids of trip kind 1],...],...]}`.

## Gathering in quests

Each quest has its own file in `DATA.BIN` (`mh_wiki_quest_data_first` to `_last`, found 2026-12-08: 0x08870BC0 picks
it from the quest id), encrypted: four 16-bit seeds, then a header (u32 size, the SHA-1 of the block followed by a
16-byte salt) and the block, every 16-bit word from offset 8 XORed with the next value of one of four generators
(`seed = seed * multiplier % modulus`, chosen by the word's position). The multipliers, moduli and salt are in the
executable (`mh_wiki_quest_key`); 0x088C2BE0 decrypts. A file that does not match its SHA-1 is an error.

The block starts with u32 offsets: +0 the quest's header (its id at +0x18, its map at +0x1C), +0x1C the gathering
points, +0x24 a table of offsets to the gathering lists (u16 weight, u16 item, up to a weight 0xFFFF; the table ends
at the first offset that is not inside the block before it). The rank comes from the quest id: the Guild's quests
below 2000 and the Village Elder's (10000s) are low rank, the Guild's 2000s and Nekoht's (11000s) high rank, the
Guild's 3000s G rank; training, arena, treasure and event quests are left out. Quests of one map and rank share their
tables but for a few, which add theirs: the file keeps, per map and rank, every item with a weight.

`"gathering":[{"map":2,"mapName":{...},"rank":"low"|"high"|"g","items":[...]},...]`. The launcher shows a night map
with its day map.

## Monster drops and quest rewards

A quest's column, byte 0x44 of its block, picks which of a monster's lists it uses: 0 the first Guild quests (ids
below 1000), 1 low rank (the Guild's 1000s, the Village Elder's), 2 high rank (the Guild's 2000s, Nekoht's),
3 treasure, 4 training, 5 G rank. Carves have a 7th column, used when a quest flag (0x400000) is set.

- Carves (found 2026-12-08: game_task 0x09AD7A08 makes the carve, the executable's 0x0886D26C draws it):
  `mh_wiki_drop_rows` (in game_sub) has 52 bytes per monster id from 1: u16[7] body carve, u16[7] tail carve,
  u16[7] shiny drop (the glowing item a monster drops), one per column, 0xFFFF for none. Each is an index
  (its bit 15 masked) in `mh_wiki_carve_lists`: u32 pointers to records of u16 percent, u16 item up to a percent
  0xFFFF. A carve draws once.
- Capture and part break rewards (the executable's 0x08872444): `mh_wiki_reward_descriptors`, 14-byte records up to a
  monster 0xFF: u8 monster, u8 kind (0x80 the capture, else the bit of the broken part in the monster's break mask),
  then u16[6], per column, an index in `mh_wiki_reward_lists` (records of u16 percent, u16 item, u16 quantity). The
  draws: `mh_wiki_capture_draws` and `mh_wiki_break_draws`, u8 per reward slot, its chance out of 32; the draws stop at
  the first miss (a capture: two rewards and a third at 22/32; a break: one). With skill 0xCD or 0xCE, the capture uses
  the next rows of the same table (not shown). The game does not name the parts.
- Quest rewards: at offset 0xC of a quest's block, 8-byte records (u8 kind, u8 flags, 2 bytes, u32 offset) up to a u16
  0xFFFF, each to records of u16 percent, u16 item, u16 quantity. Kind 0 with flag 0x80 is the main list, kind 1 an
  additional one; the treasure and training quests' other kinds are left out. The percentages are per reward drawn.
- The menu text names the monsters twice: the first list (by id, `103 + id`) gives a subspecies its species' name, the
  second (from 193) names it ("Pink Rathian") but leaves out the dummies and one duplicate. The second is aligned with
  the first on the reference language, in order, by the names' last word; when that does not use the whole list, the
  first list's names are kept.

- A quest's large monsters: at offset 0x14 of its block, 16-byte waves (u32 flag, 0 ends the list, u32, u32 offset
  of an id list, u32 offset of the records) each to 0x3C-byte records up to a u16 0xFFFF; a monster's id is the low
  half of a record's first u32 (the high half is a flag).
- The gallery's notes (menu text from 682, 61 entries) begin with "[Name: Class]"; those with a class and a monster's
  name (on the reference language) are the monster's notes, each language's at the same place. Not every monster has
  one (no subspecies does).

- The monster icons are image 2 of `mh_wiki_item_icon_file` (256x296, 36-pixel cells, 7 a row; cell 36 is a question
  mark). The game's table from a monster to its cell was not found: the extractor carries one (`kMonsterIcons`), made
  on 2026-12-08 by comparing each cell with the monster icons of a community wiki and checking each pair by eye. Cells
  38 (a hunter) and 46 (probably Fatalis) have no monster; the subspecies have no cell (the launcher shows their
  species' icon). The sheet is `"monsterIcons":{"size":36,"columns":7,"unknown":36,"sheet":"data:image/png;base64,..."}`
  and a monster's cell its `"icon"`.

`"monsterDrops":[{"monster":1,"carve":[col 0,...,col 6],"tail":[...],"shiny":[...],"rewards":[{"capture":true,
"lists":[col 0,...,col 5]},{"part":1,"lists":[...]}]}]` (a list is `[[item, percent], ...]`, with a quantity for the
rewards, or null), `"captureDraws":[32,32,22,0]`, `"breakDraws":[...]`,
`"questRewards":[{"id":1,"column":0,"lists":[{"additional":false,"items":[[item, percent, quantity],...]}]}]`,
`"questMonsters":[{"id":1,"monsters":[77]}]`, and in `monsters`, `"kind":{"en":"Wyvern",...}` and
`"notes":[{"en":"...",...}]`.
The launcher shows the low, high and G rank columns, and the first Guild quests' when it differs from low rank. A
column can be filled for a monster that no quest of that rank has.

## Armor sets and skills

The skills a tree's total gives are `mh_wiki_skill_activations` (0x089B7B60, found 2026-12-08: 0x088D8984 reads it
whenever the equipment changes): a 7-byte record per tree, the tree then the skill at -20, -15, -10, +10, +15 and +20
points or more (0 none), up to a tree 0xFF. The game compares the total to these six thresholds only; Torso Inc (tree 1)
is not in the table: a piece with it counts the chest's points once more. Each tree in `skillTrees` gets `skills`,
`[{"points":15,"skill":2},...]`, from the most points to the fewest, each skill at the threshold it starts at.

The game has no armor sets: it lists each piece on its own. The launcher makes them: the pieces of one rarity with the
same five resistances (the pieces of a set share them), and when that leaves several pieces for one part, the pieces
whose names start alike (their first two characters in the Japanese text), the n-th piece of each part (by number)
making the n-th set. A set's name is the words most of its pieces' names have; in the Japanese text, which has no
spaces, the longest start most of them share, up to a bracket ("夜叉【御面】": "夜叉"), and the grade they end with
("レウスヘルムＳ": "レウスＳ"). The game's text in boxes is joined in one line, without spaces in Japanese. A set's page adds up its pieces (defense, resistances, price, the first recipe of each) and
its skill points, with the skills they give; a decoration's page shows its skill points and what the trees give.

## Quest pages

The launcher groups the quests by their number (Village Elder 10000s, Nekoht 11000s, Guild low rank below 2000, high
rank 2000s, G rank 3000s, treasure 4000s, Training School 20000s), then by their level: the quest information file
they come from (`DATA.BIN` 5342 to 5352 hold levels 1 to 11; 5353 repeats quests listed elsewhere, shown once). Each
quest has a page with what the quest board shows (client, description, goal, failure conditions, the two lines of
main monsters), its fee, reward, time and map, its large monsters and its rewards.

Freedom Unite, Freedom 2, Freedom, Portable 3rd HD and 3 Ultimate also export `quests[].keyQuest`: in Freedom Unite, from
the quest-list flag and quest-id ranges the in-game key-quest labels use; in the others, as their own pages say
(`26-wiki-mh3u.md` to `29-wiki-mhf1.md`). The quest list and detail pages show a **Key quest** badge; **All quests / Key quests**
filters compose with group, level and text search. All quests remain in the file, including those hidden by a filter,
so monster and reward links are unchanged. This wiki feature does not depend on the launcher's in-game **Key quest
labels** option. It does not infer urgent quests or every prerequisite for progression.

4 Ultimate and Dos do not have the field: in neither was the game's own list proven, and the page shows no filter for them.
Older wiki caches must be read again with a matching updated game program (Freedom Unite schema 12, Freedom 2 schema 3, the
others 4). Missing key-quest data is not interpreted as a complete list with no key quests.

## The page

`launcher/ui/src/Wiki.tsx` (and `WeaponTree.tsx`, a weapon's upgrade tree). The page opens on a game chosen at its top,
among those that have a wiki. What is particular to a game (item families, quest groups, shop names...) is in
`launcher/ui/src/wikiGames.ts`; what a game leaves out there is read from its file, or not shown, and a tab without data is
hidden. The copy
it reads is the one selected in the Library, else the first supported copy of that game. The launcher stays usable
while the game runs: the "game running" screen can be set aside (Back to the launcher, or Back), and a badge in the
corner brings it back, so the wiki can be read during a hunt.

## The file

`{"schema":12,"game":"mhfu","disc":"ULES01213","languages":["en","fr",...], "items":[...], "itemIcons":{...}, "weapons":[...],
"rarityColors":[...], "weaponIcons":{...}, "shops":[...], "farm":{...}, "quests":[...], "gathering":[...], "questRewards":[...], "monsterDrops":[...], ...}`.
Texts are objects keyed by language. A table the region map does not give is left out rather than empty.
`schema` goes up whenever the layout changes (the reader's `kSchemaVersion` and `Launcher::wiki_schema`
together, a number per game); the
launcher then reads the copy again.

## Monster weaknesses

`monsters[].weakness` is one or two of `fire`, `water`, `ice`, `thunder`, `dragon`, shown as a small sign on the top right corner
of the monster's icon and as a line on its page. The games have no such list: it is worked out
(`games/shared/monster_weakness.hpp`) from their table of the percentage of damage each part of the body takes. The element with
the largest sum over the parts is the weakness, with a second one that reaches nine tenths of it; when more do, the key is left
out. It is the monster's usual state: an enraged or otherwise changed one can have another table, which is not read.

| Game | Where |
|---|---|
| Freedom Unite, Freedom 2, Freedom | `mh_wiki_monster_parts`, in `game_task.ovl`: 464, 448 or 400 bytes per monster |
| Dos | `monster_parts` in `layout.hpp`, in `gm_sub.bin` |
| Portable 3rd | `kMonsterParts`: in each monster's overlay (`emNNNm0.ovl`) |
| 3 Ultimate | `/arc/enemy/emNNN.arc`, `em_status00` |
| 4 Ultimate | `/data/em_data.arc`, `enemy\emNNN\data\emNNN` of type `0x3d8bbbac` |

A row is cutting, impact, shots, fire, water, ice, thunder, dragon (Freedom has no ice), then dizziness and fatigue in the later games.

## Keys of other games

Optional keys that 4 Ultimate added (types in `bridge.ts`):

| Key | Shown as |
|---|---|
| `dropColumns` | the names of the drop lists' columns, also `questRewards[].column` |
| `quests[].group`, `text.*.subGoal` | the group chips; "Sub-quest" |
| `questMonsters[].intruders` | "May also appear", with the percentage |
| `questRewards[].lists[].repel`, `.subquest` | "When repelled", "Sub-quest rewards" |
| `monsterDrops[].frenzy`, `.rewards[].name` | "Frenzied or apex"; the name is the title of its table |
| `weapons[].element.awaken`, `.status.awaken` | in parentheses: needs the Awaken skill |
| `weapons[].shelling`, `.phial` | a line each |
| `decorations[].create` | every recipe |
| `combinations[].min`, `.max` | "makes 2-4" |
| `shops[].special` | "On a condition of its own, apart from the stages" |
| `skills[].description`, `skillTrees[].description` | on the set's page and in the skill table |
| `monsterIcons.count` | the number of cells in the sheet |

`weapons[].sharpness` and `rawAttack` are in the files of both games and not shown. Monsters that share a name are
numbered in 4 Ultimate ("Rajang", "Rajang (2)"): the game's text does not tell them apart.

## Adding a game

1. A reader in `games/<id>/wiki/` with its own `kSchemaVersion`, and `--extract-wiki` in its program with the exit codes
   above. A 3DS game only needs a branch in `read_wiki` (`wiki_extract.cpp`) and its library in `platforms/3ds/CMakeLists.txt`.
2. Its line in `Launcher::wiki_schema`, and in the test that compares the numbers.
3. Its entry in `wikiGames.ts`; `id` and `title` are enough to start.

## Later

- The Mushroom Tree, the bee hives, the Pokke Points prices from the game itself, the number of carves per monster,
  the names of the breakable parts, the game's table from a monster to its icon.
- An in-game overlay reading the same file.
- The remaining releases of Freedom, Freedom 2, 3 Ultimate and Portable 3rd.
