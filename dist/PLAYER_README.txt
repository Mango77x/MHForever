MHForever @VERSION@
An unofficial Monster Hunter recompilation project
===================================================

MHForever lets you play classic Monster Hunter games natively on your PC: Freedom Unite, Freedom,
Freedom 2 and Portable 3rd (PSP), Dos (PS2), 3 Ultimate (3DS and Wii U), and
4 Ultimate and 4G (3DS).
It is NOT affiliated with, endorsed by or sponsored by Capcom, Sony or Nintendo.
It contains none of the game's assets (no disc image, graphics, audio or text): you need your own copy
of the game.


What you need
-------------
* Windows 10 or 11, 64-bit.
* Your own copy of one of the games:
  Monster Hunter Freedom Unite: a plain (uncompressed) .iso image of the
  European (disc ID ULES01213) or North American (disc ID ULUS10391) release, or of Monster Hunter Portable 2nd G,
  the Japanese release (disc ID ULJM05500), version 1.01. A Japanese image patched with FUComplete's own tool
  (v1.4.0, https://fucomplete.github.io) works too, as its own copy.
  Monster Hunter Freedom plays too: the European (ULES00318), North American (ULUS10084) and
  Japanese (Monster Hunter Portable, ULJM05066) releases, and each of them patched with Freedom DX
  (v1.8.6, https://github.com/SilverJolteon/FreedomDX) as its own copy.
  Monster Hunter Freedom 2 plays too: the European (ULES00851) and North American (ULUS10266) releases.
  Monster Hunter Portable 3rd plays too: the Japanese release (ULJM05800) and its HD Ver. (NPJB40001, a PSP image in
  .iso), each as it is or with the English fan patch.
  Monster Hunter 2 (Dos, PlayStation 2) plays too: an .iso of the Japanese disc (SLPM-66280), as it is or with the
  English fan patch. It needs a processor with AVX2 (Intel from
  2013, AMD from 2015) and is offline only.
  Monster Hunter 3 Ultimate plays too: for the 3DS, a decrypted, untrimmed .cci (or .3ds) image of your own European
  (CTR-P-AMHP) or North American (CTR-P-AMHE) cartridge; for the Wii U, a decrypted .wua of your own European
  (WUP-P-AHDP) or North American (WUP-P-AHDE) copy.
  Monster Hunter 4 Ultimate (3DS) plays too: a decrypted, untrimmed .cci (or .3ds) image of your own
  European (CTR-P-BFGP) or North American (CTR-P-BFGE) cartridge. To play it with its official 1.1 update, add
  the decrypted update (.cia) from your own 3DS in Game settings, or add a copy that already includes it.
  Monster Hunter 4G, the Japanese release, plays the same way from its second print (CTR-P-BFGJ, Rev 1), without its
  update.
  The 3DS and Wii U games are offline only. Reports are very welcome.
  CSO/ZSO compressed images are not supported. You can add several: choose which one to play in the Library.
* A controller is optional. Gamepads work out of the box (tested with a PS5 DualSense).
  Keyboard: arrows = D-pad, WASD = analog stick, K/L/J/I = cross/circle/square/triangle,
  Q/E = L/R, Enter = Start, Backspace = Select. Change them, and the controller's buttons, in Game settings → Controls
  or from the in-game menu (Escape, Controls tab).
  Escape (or the controller's guide button) opens a menu over the game, which keeps running: volume, resolution,
  frame rate, fullscreen and quit. It works with the keyboard, a controller or the mouse.


How to play
-----------
1. Unzip this folder anywhere you can write to (not "Program Files").
2. Open MHForever.exe. (Keep the app folder next to it: the games and what they need are in there.)
3. Add your copy (.iso, .cci or .wua). The launcher checks your copy and prepares what it needs from it.
   In Settings you can choose to keep a copy of the image in MHForever's own folder.
4. Press Play.

When a new version is out, the launcher says so: "Update now" downloads it, checks it and restarts.
Settings > Check for updates turns this off.

Your saves are stored in Documents\MHForever\saves (one folder per game), so updating MHForever never loses them.
Settings > Storage > Saves folder keeps them in another folder of your choice (your saves are copied there).
They use the same format as the PSP and PPSSPP: you can bring your own saves from a PSP memory stick or from
PPSSPP with Game settings > Saves > Choose folder (saves of your own version of the game only; the one you have now is
kept in a backup folder), and you can copy MHForever's saves into PPSSPP's memory stick folder.
If you played an older version, the "memstick" folder next to its MHForever.exe is copied there
the first time you press Play (copy it next to the new MHForever.exe if you unzipped a new folder).
Prepared game data, your settings and your library are stored in %APPDATA%\MHForever. Removing
a game from the launcher deletes only its prepared data (never your original .iso or your saves).


Windows may warn you
--------------------
MHForever.exe and the game programs are not digitally signed. Windows SmartScreen can show
"Windows protected your PC": choose "More info" and then "Run anyway". The launcher
also needs the Microsoft Edge WebView2 runtime, which Windows 10/11 normally includes.


Status
------
Early software: expect rough edges. The PSP games run at 30 fps, as on the original console. Game settings
also offers 60 to 180 fps (any multiple of 30): the game still runs at 30 and the extra pictures
are drawn in between, and heavy scenes may not hold the highest rates.
Game settings has many more options, most of them off until you turn them on: widescreen, projected shadows,
another text font, the analog and mouse cameras and, in Freedom Unite, hold to gather, a sharpness gauge...
Freedom Unite, Portable 3rd (HD Ver.), 3 Ultimate (Europe) and 4 Ultimate also have a wiki of their items, weapons, armor, monsters and quests, read from your own copy.
Online play (every PSP game): in the launcher, Settings > Online, pick a server.
They are the PSP ad hoc servers PPSSPP uses, so you meet other MHForever players and PPSSPP players in the game's own
Gathering Hall and hunt together. Offline is the default: then nothing is contacted. The server
shows your name and your game on its public status page; in their usual mode,
servers do not show your address to other players.
Private rooms: on the Home screen, "Create room" gives you a code (like K7QF-29XM) to send to your
friends, and "Join with code" takes theirs. Only players with the same code and the same server meet
in the Gathering Hall; "Back to public halls" brings you back to everyone. You can also switch, copy, type or
paste a code, leave a room and change the server in the game (Escape > Online).
Friends: in the launcher, Friends shows your friend code. Your friend presses "Let friends add me",
you type their code, they accept. You then see who is online and where, and can invite them or join
their room in one click, from the launcher or from the game's Online tab. Friends meet through public
Nostr relays: no account, and your friends never see your address (the relays do, as game servers do).
Escape opens the menu without pausing the game, so you do not drop out of a quest. It works with the
mouse, the keyboard or a controller.

HD textures: texture packs made for PPSSPP, such as KHD, work too. Download one, unzip it, and choose its
folder in Game settings > Texture pack: the launcher shows what it holds for your release, then copies it into
MHForever's folder or uses it where it is. Escape > Video turns it off and on while you play.

Help, reports and news: Discord, https://discord.gg/6xrxY2buDf


Source code and licenses
------------------------
MHForever is free software, GPL-3.0-or-later: see app\LICENSE.
Source code of MHForever and bug reports: https://github.com/Mango77x/MHForever
Third-party components and their licenses: THIRD_PARTY.md and the licenses folder, in the app folder.
If the game closes right away, its log is app\game.log (the launcher shows its last lines).
