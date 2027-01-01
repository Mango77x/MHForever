# 34 — HunterVerse

[HunterVerse](https://hunstermonter.net) is a community network for Monster Hunter on PSP: an OpenVPN network, and an ad
hoc server that can only be reached on it. Its players use PPSSPP. MHForever's PSP games can play there, Freedom Unite
first of all, and on Linux the game brings the VPN up by itself.

## 1. For the player
1. Sign up on HunterVerse's website and activate the account on its Discord. It e-mails a certificate file (`.ovpn`),
   which is for that player only.
2. In the launcher: Settings → Online → HunterVerse → choose that file.
3. Type `!ip` in HunterVerse's Discord and enter the address for Freedom Unite in the same place.
4. Play. The VPN connects when the game starts and ends with it. A notice in the game, and the Online tab of its menu, say
   how it is doing. Enter the Online Gathering Hall as usual.

To meet others, use the public halls: a private room (`14-rooms-and-friends.md`) is only for MHForever players with its code.
HunterVerse's rules apply, among them no cheating: mods and game options that give an advantage do not belong there.

**Windows, macOS, Android, Steam Deck:** the VPN by itself is Linux only (a Steam Deck is Linux). Elsewhere, connect with
the OpenVPN app, enter the server's address, and choose HunterVerse without a certificate.

## 2. How it differs from the other servers
| | The other servers (`08-multiplayer.md`) | HunterVerse |
|---|---|---|
| Who is where (TCP 27312) | the server | the same protocol, on the VPN |
| PDP and PTP (the game itself) | through the server's relay (TCP 27313), ports + 10000 | UDP and TCP straight to the other player's VPN address, the game's own ports ("port offset" 0) |
| What others can see | nothing | the player's address on the VPN, not the real one |

The server tells each player in a group the others' MAC and IPv4 address; that address is the peer's id
(`AemuLink`, `LinkEvent::id`). `DirectSockets` (`direct_sockets.cpp`) does what PPSSPP (read at v1.16.6) does with it:
- PDP is one UDP datagram, nothing added. A datagram from an address nobody in the group has is dropped; one to a player
  who left is lost without an error; one larger than the game's buffer stays queued and its size is reported.
- PTP is one TCP stream. A refused connection is "would block" and is tried again, since the other game may open its side
  a moment later. Sockets close with a reset, so that the same ports connect again for the next quest. Bytes the other
  side has not acknowledged yet get up to a second first, which PPSSPP does not do.
- Sockets are bound to the VPN address only.
- MHForever's own message about swapped equipment is not sent there: PPSSPP would hand it to the game.

## 3. The VPN without root
`mhf-vpn` (`platforms/psp/vpn`), started by the game, makes a user and a network namespace, which any user may do, and runs
OpenVPN in it:

    game <-- sockets --> [ namespace: OpenVPN, tun ] <-- 127.0.0.1 --> carrier (outside) <--> VPN server

- The computer's interfaces, routes, DNS and firewall are never touched, and no other program's traffic uses the VPN. What
  the server pushes (`redirect-gateway`, DNS) is ignored.
- The game asks `mhf-vpn` for each socket and gets it over a Unix socket: a socket stays in the namespace it was made in.
- When the game ends, also by a crash, its end of the connection closes and the VPN goes down.
- The certificate file is read by `profile.cpp`, which keeps a list of known settings and drops the rest, so a file cannot
  run a program or write a file. OpenVPN gets the result from memory: the private key is in no temporary file. The
  launcher's copy (`hunterverse.ovpn` in its data folder) can be read by the user alone.
- A lost connection comes back by itself. Several `remote` lines are tried in turn.

It needs unprivileged user namespaces and `/dev/net/tun`. A system that forbids them gets a message, and the player can
run the VPN themselves.

OpenVPN is the one built with `-DMHF_BUNDLED_OPENVPN=ON` (`mhf-openvpn`), else the system's `openvpn`. `MHF_OPENVPN` and
`MHF_VPN_HELPER` name others.

Command line: `--adhoc-server hunterverse [--hunterverse-vpn <file.ovpn>] [--hunterverse-host <address[:port]>]`. Without
a file, the computer's own network is used. Without an address, the VPN's gateway is taken for the server, a guess that
the real network may not bear out.

## 4. Tests
- `psp_direct_sockets`: two players with each other, and with plain UDP and TCP sockets in PPSSPP's place.
- `psp_vpn_profile`: what is kept of a certificate file.
- `platforms/psp/tests/hunterverse_server/run.sh` (Docker): a stand-in with a real OpenVPN server and an ad hoc server
  that follows PPSSPP's. Two players bring their VPN up as a normal user, log in, meet in a group, and exchange datagrams
  (to 4,000 bytes) and a stream. UDP and TCP, `subnet` and `net30` [passes, 2027-01-01].
- **The real game**, Monster Hunter Freedom (Europe, ULES00318), two copies on one computer, each with its own certificate,
  against the same stand-in. Each brought its VPN up by itself at the start. They met in the Online Gathering Hall, one
  posted a quest and the other joined it from the board, and they left on it together: each saw the other move. The quest
  went on after the VPN server was frozen for 12 seconds. Not played: a whole hunt, or the return to the hall
  [played by script, 2027-01-01].

**Not verified:** the real HunterVerse, which needs a member's certificate; and Freedom Unite itself, or a real PPSSPP, on
the other end. What HunterVerse's own certificate file and server look like is taken from its public guides.
