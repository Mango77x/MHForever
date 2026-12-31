# 31 — Wishlist

A list of what the player wants, made in the launcher's Wiki (`17-wiki.md`) and compared with what the hunter has while the game
runs. Items, pieces of equipment, or the materials one of a piece's recipes needs. Made on 2026-12-30.

## Where it works

- The list itself: every game with a wiki.
- What the hunter has, and the card in the game: Freedom Unite, in the releases where the item sets are mapped (`06-mhfu-module.md`).

## The files

In the copy's saves folder, `MHForever/wishlist/`. `core/host/wishlist.{hpp,cpp}` has the format of the two files the launcher and
the game share, tested without a game.

| File | Written by | Holds |
|---|---|---|
| `wishlist.json` | the launcher | the entries as the page has them |
| `wanted.txt` | the launcher | what they ask for: each item once with the whole quantity, each piece, and their names |
| `owned.txt` | the game | every item in the pouch and the item box, every piece in the equipment box |

Each is replaced in one step, and ends with an `end` line. The names come from the player's own copy and stay on their machine.
The game looks at `wanted.txt` twice a second, so a change in the launcher shows while playing. `owned.txt` is written when
something changed, and stays when the game ends: the page then shows the last numbers. The page reads it every two seconds.

## Whose list

- The files in `wishlist/` are the list every hunter shares. `wishlist/hunters/<key>/` has a hunter's own, the same files; the key
  is the name's UTF-8 bytes in hex.
- The game shows the loaded hunter's own list when there is one, else the shared one. It writes `owned.txt` in the hunter's
  folder, with or without a list, so the launcher knows the hunters that were loaded. The page also takes a name typed by hand.
- The page opens the list of the hunter last played (the newest `owned.txt`), and beside the shared list shows that hunter's numbers.
- An item's or a piece's page asks which list to add to, once a hunter is known: any list, the one shown or not. Picking a hunter
  without a list makes one.
- Deleting a hunter's list leaves `owned.txt`. The shared list can only be emptied.
- Two hunters of the same name in one copy have the same list, and a hunter that changes name starts without one.

## In the game

- `games/mhfu/host/wishlist.cpp` only reads the game's memory (`hunter_box.hpp`), and never while no hunter is loaded.
- Y shows and hides the card, in the village and in quests. It is an action like the hall chat's (`wiki.wishlist`,
  `core/host/game_actions.cpp`): the advanced controls bind it to another key or to a controller's button, which has none at first.
- The card (`draw_wishlist`, `core/overlay/menu.cpp`) shows 14 rows, what is missing first.

## Not there yet

- The other games: where they keep the boxes is not mapped.
- What is worn is not counted apart from the equipment box.
