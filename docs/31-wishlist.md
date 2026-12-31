# 31 — Wishlist

A list of what the player wants, made in the launcher's Wiki (`17-wiki.md`) and compared with what the hunter has while the game
runs. Items, pieces of equipment, or the materials one of a piece's recipes needs. Made on 2026-12-30.

## Where it works

- The list itself: every game with a wiki.
- What the hunter has, and the card in the game: Freedom Unite, in the releases where the item sets are mapped (`06-mhfu-module.md`).

## The files

In the copy's saves folder, `MHForever/wishlist/`. One list per copy, for all its hunters. `core/host/wishlist.{hpp,cpp}` has the
format of the two shared ones, tested without a game.

| File | Written by | Holds |
|---|---|---|
| `wishlist.json` | the launcher | the entries as the page has them |
| `wanted.txt` | the launcher | what they ask for: each item once with the whole quantity, each piece, and their names |
| `owned.txt` | the game | every item in the pouch and the item box, every piece in the equipment box |

Each is replaced in one step, and ends with an `end` line. The names come from the player's own copy and stay on their machine.
The game looks at `wanted.txt` twice a second, so a change in the launcher shows while playing. `owned.txt` is written when
something changed, and stays when the game ends: the page then shows the last numbers. The page reads it every two seconds.

## In the game

- `games/mhfu/host/wishlist.cpp` only reads the game's memory (`hunter_box.hpp`), and never while no hunter is loaded.
- Y shows and hides the card, in the village and in quests. It is an action like the hall chat's (`wiki.wishlist`,
  `core/host/game_actions.cpp`): the advanced controls bind it to another key or to a controller's button, which has none at first.
- The card (`draw_wishlist`, `core/overlay/menu.cpp`) shows 14 rows, what is missing first.

## Not there yet

- The other games: where they keep the boxes is not mapped.
- Counting per hunter: with several hunters in one copy, the numbers are those of the one last played.
- What is worn is not counted apart from the equipment box.
