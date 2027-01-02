# 26 — Game wiki: 3 Ultimate's data

Where the wiki (`17-wiki.md`) finds 3 Ultimate's data in the player's cartridge, how each table is laid out, how it was
checked, and what is missing. Mapped on 2026-12-29 on the European release (CTR-P-AMHP), 1.0. Addresses and layouts only:
the data stays in the player's copy.

`mhf_3ds_play <image> --extract-wiki <file>` reads the cartridge's own executable and archives, never an update's or a
mod's. The reader is `games/mh3u/wiki/`: `source` (archives, texts), `items`, `equipment` and `quests`. All addresses are
guest addresses; the executable is loaded at 0x00100000. The North American executable has the same text size but its
tables were not checked: it has no wiki (exit code 3).

## Archives and texts

- An archive (`.arc`) is laid out as 4 Ultimate's (`25-wiki-mh4u.md`), version 0x10.
- A text resource (`GMD\0`, type 0x242bb29a, version 0x00010201): u32 count at +16, u32 size of the texts at +24. The texts
  are the last `size` bytes, UTF-8, each ended by a zero. An empty text keeps its index.
- Each language has its own archive and resource, with the suffix `_eng`, `_fre`, `_ger`, `_spa` or `_ita`. Colour tags are
  removed. All 3115 text resources of the cartridge parse.

## Items, skills, decorations, combinations and shops

Texts: `/arc/ID/ID_lb`, `GUI\font\` `Item00`, `ItemDetail`, `Skill_Type`, `Skill_Type_Exp`, `Skill`, `Skill_Exp`.

**Items.** 0x00B92A78, 1533 records of 20 bytes, by item id: u8 kind (1 ammunition, 4 coating), u8 rarity - 1, u8 flags (8
used in the field), u8 carry limit, u8 icon, u8 colour, u16 decoration index at +10, u32 buy price at +12, u32 sell price at
+16. The buy price is the table's, not a sign that a shop sells the item. Placeholders are left out.

The European game takes the name and description of 18 items from other messages (the lookup at 0x00134050): the reader has
the same list. The items keep their ids.

**Skills.** 0x00BA468C, 125 records of 28 bytes: u16 tree, then six pairs of s8 points (+2) and u16 skill (+4), 4 bytes
apart. A skill repeated at several thresholds keeps the one nearest zero.

**Decorations.** 0x00B92100, 202 records of 12 bytes: u16 slots, u16 item, two pairs of u8 tree and s8 points at +8. Recipes:
0x00BE885C, 236 records of 24 bytes: u16 item at +2, four pairs of u16 material and u16 quantity at +4.

**Combinations.** 0x00B91CE2, 82 groups: u16 ingredient, u8 count, u8 first record, into 0x00B91762 (176 records of 8 bytes: u16
ingredient, u16 result, u8 rate index, u8 quantity index). The menu's order is at 0x00B91E2E; its 176 pairs match the
records' one for one. Rates 0x00B9170E, quantities 0x00B91720 (pointers) and 0x00B9174C (maximum).

**Shops.** Lists of 6 bytes: u16 item, u16 condition, u8 flag, ended by item 0. 0x00BA22B8 Moga Village, 0x00BA24E0 Port
Tanzia, and five lists without conditions, shown as the merchant's. Which event unlocks each condition is not known.

## Weapons and armor

Texts: `/arc/ID/msg/ID_equipmsg_08` (armor and great swords) to `_20`, by equipment id. As for items, some weapons take
their texts from another index (the lookup at 0x00133A9C).

**Weapons.** 0x00BA353C, a pointer per class (index 5 is not used). Blades 28 bytes, ranged weapons 100:

| | Blade | Ranged |
|---|---|---|
| rarity - 1 (u8) | +2 | +2 |
| price (u32) | +4 | +12 |
| raw attack (u16) | +10 | +4 |
| defense (u8) | +12 | +6 |
| affinity (s8) | +13 | +18 |
| slots (u8) | +20 | +17 |

- The attack shown is the raw attack times the class's multiplier (0x00BA2BF8, u32) divided by 100.
- Element at +14 and status at +18 on a blade: u8 type, s8 amount in tens, negative when it needs Awaken. A bow has one pair
  at +20, a status when bit 13 of the word at +48 is set.
- Byte 3 is a gunlance's shelling (type is the remainder by 3, level the quotient plus 1) and a switch axe's phial.
- Sharpness: u8 pattern at +8, u8 level at +9. 0x00BA3C50, 91 patterns of seven cumulative u32; the bar ends at
  150 + 50 * level, 450 at most.

**Upgrades.** 0x00C06BB4, a pointer per class, 28 bytes per weapon: its four upgrade materials (u16 item, u16 quantity) at +0
and up to five successors (u16) at +16.

**Armor.** 0x00BC0038, a pointer per slot (body, arms, waist, legs, head), 24 bytes: u8 defense, u8 mask at +6 (1 male, 2
female, 4 blademaster, 8 gunner), u8 rarity - 1 at +7, five s8 resistances at +8 (fire, water, thunder, ice, dragon), u8
slots at +13, five pairs of u8 tree and s8 points at +14.

**Forging.** 0x00C06B4C (armor) and 0x00C06B64 (weapons), pointers to lists of 24 bytes ended by id 0xFFFF: u16 id at +2, four
pairs of u16 item and u16 quantity at +4. Records with 0 at +20 are placeholders.

## Quests

`/arc/quest/eu/quest00.arc`, type 0x1bbfd18e. A quest (`QTDS`, version 5) is a sequence: name, u16 id, goal, 24 bytes (u8
stars, u8 map, u16 minutes at +22), failure, 6 bytes, client, description, then a block of 442 bytes. Each text is five
strings with their u32 length, in the order English, French, German, Italian, Spanish. Ids below 1100 are tutorials and
free hunts, left out. In the block:

- +0 two small monsters (u8); +10 five records of 11 bytes, u16 large monster first;
- +71 and +75 two interleaved reward boxes of 32 slots, 8 bytes apart: u16 item, u8 quantity, u8 chance;
- +327 fee, +331 reward (u32); +347 rank (0 low, 1 high, 2 G); +405 objective type, +409 its id, +411 its count.

**Key quests.** No table or flag has them. Two functions move the progress on, the village's at 0x0060C4C4 and the port's at
0x00606F3C: for each step they ask 0x0099B62C whether a quest is done, with its id in r1, then set the step's flag
(0x005F2CB0). The reader follows the constants in the registers through them and keeps the ids asked for, without the
urgent quests (2201 to 2905, 12201 to 12801). In the village it keeps those from
0x0060C644 on: the three asked for before (1613, 1712, 1810) are for something else, though 1810 is asked for again later.
A quest counts when the game asks for it, even where some of several are enough (any two of 1402 to 1406, two of four at nine
stars), and the story's single quests count too. That makes 37 village quests and 36 port quests.

A reward without a chance is shown as certain. That is inferred from the layout (such slots come beside draws that already
total 100), not from the code that draws them. One box totals 110 and is shown as stored.

## Monsters, drops and gathering

Texts: `/arc/ID/ID_stmenu`, `GUI\font\` `Monster` (names by id, kinds from 128) and `HNote`, in the order of the notebook
(0x00BA338C, 72 records of 6 bytes).

- **Carves.** 0x00C21D98, a pointer per monster to 16-byte records, u16 list first. Lists: 0x00C1F610, 0x7E8 bytes per rank, u16
  chance and u16 item, ended by 0xFFFF. A severed tail is the list 101 further. Shiny drops: 0x00C21EF0, u16 list per monster.
- **Captures and breaks.** 0x00C21F9C, 203 pointers per rank: u16 item, u8 quantity, u8 chance, ended by item 0. A monster's slots
  go from 0x00B0544A to 0x00B054F6 (u16 per monster), the capture first. Which slot is which is inferred from their contents.
- **Gathering.** 0x00C17A18, pointers per stage to its fixed points' lists, and 15 further to its random points'. The lists of all
  ranks are together: the page shows what a map can give, without a rank.

Every carve, capture, break and gathering list read totals 100.

## Not found, or left out

- Armor prices.
- Bowgun ammunition, bow shots and coatings, hunting horn notes, a dual blades' second element.
- Break rewards of monsters that cannot be captured, the names of the parts, alternate drop lists, horn carves.
- Monsters that may join a quest, and what unlocks a quest (but the key quests).
- Gathering by rank or by area, and fishing.

## Icons

- Items and weapons: `GUI\Texture\common\td_icon_ID` in `/arc/ID/ID_lb_eng.arc`, 512 by 512, squares of 22 pixels, ten to a row. An
  item's record gives its icon (+4) and its colour (+5).
- Item colours: 14 at 0x00CB9964, built at start by the code at 0x00A5197C. Rarity colours: ten at 0x00CB986C, by the code at
  0x00A501A4. The reader runs those two pieces of straight-line code, as it does for 4 Ultimate.
- A weapon class's icon: u8 per class index at 0x00B91555.
- Monsters: `GUI\Texture\common\td_icon_m_ID_eng` in `/arc/ID/ID_com_eng.arc`, cells of 54 pixels, nine to a row (0x0051B380); u16 per
  monster id at 0x00B91572. Slagtoth has none: the page shows the question mark.
