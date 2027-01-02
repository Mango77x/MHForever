# 34 — Ad hoc servers on a VPN

Some communities play PSP games on a VPN: an OpenVPN network, and an ad hoc server that can only be reached on it.
[HunsterVerse](https://hunstermonter.net), for Monster Hunter, is one; its players use PPSSPP. MHForever's PSP games can
play on such a network, and on Linux the game brings the VPN up by itself. In Settings → Online it is the choice
"VPN server", and for the game program the server `vpn`.

Two things make it different from the servers of `08-multiplayer.md`: the game's sockets go **straight to the other
players** instead of through a relay (section 2), and the game can **run an OpenVPN network itself, without root**
(section 3). None of it knows which network it is on. Section 5 says which networks it fits.

## 1. For the player

1. Get the certificate file (`.ovpn`) of the network, which is for that player only, and the address its ad hoc server
   has on the VPN. The network's people give both.
2. In the launcher: Settings → Online → VPN server → choose that file.
3. Enter the server's address in the same place.
4. Play. The VPN connects when the game starts and ends with it. A notice in the game, and the Online tab of its menu, say
   how it is doing. Enter the Online Gathering Hall as usual.

To meet others, use the public halls: a private room (`14-rooms-and-friends.md`) is only for MHForever players with its code.
The network's own rules apply. Where they forbid cheating, mods and game options that give an advantage do not belong.

**Windows, macOS, Android:** the game runs the VPN itself on Linux only (a Steam Deck is Linux). Elsewhere, connect to
the VPN first (with the OpenVPN app), then choose "VPN server" in the launcher and enter the server's address; no
certificate is asked for.

**A server with a relay** (most are) does not need any of this, also on a VPN: connect to the VPN and enter the server
under "LAN, VPN or custom server".

What the player is told when it does not work (the notice, and the Online tab):

| Message | Cause |
|---|---|
| Choose your VPN certificate (.ovpn) in the launcher | no certificate and no address: nothing to connect with |
| OpenVPN was not found. Install the package "openvpn". | a build without `mhf-openvpn`, on a system without OpenVPN |
| This system does not let the game run a VPN of its own … | user namespaces are off or restricted, or there is no `/dev/net/tun` |
| The VPN server refused this certificate / … has expired / … was revoked | OpenVPN's log said so; it is not tried again |
| The VPN server does not answer, trying again... | the next `remote` of the file is tried, without end |
| The VPN was lost, connecting again... | the same address afterwards keeps the hall and the quest |
| The VPN is up, but the server's address is missing | the VPN names no gateway: enter the server's address |
| The server at … does not answer | the VPN is up and the address is wrong, or the server is down |

## 2. Straight to the other players

| | The other servers (`08-multiplayer.md`) | A VPN server |
|---|---|---|
| Who is where (TCP 27312) | the server | the same protocol, on the VPN |
| PDP and PTP (the game itself) | through the server's relay (TCP 27313), ports + 10000 | UDP and TCP straight to the other player's VPN address, the game's own ports ("port offset" 0) |
| What others can see | nothing | the player's address on the VPN, not the real one |

The server tells each player in a group the others' MAC and IPv4 address; that address is the peer's id
(`AemuLink`, `LinkEvent::id`). The HLE of `sceNetAdhoc` talks to `AdhocSockets` (`adhoc_sockets.hpp`), which has two
kinds: `Sockets`, through a relay, and `DirectSockets` (`direct_sockets.cpp`), which does what PPSSPP (read at v1.16.6)
does without one:

- PDP is one UDP datagram, nothing added. A datagram from an address nobody in the group has is dropped; one to a player
  who left is lost without an error; one larger than the game's buffer stays queued and its size is reported.
- PTP is one TCP stream. A refused connection is "would block" and is tried again, since the other game may open its side
  a moment later. Sockets close with a reset, so that the same ports connect again for the next quest. Bytes the other
  side has not acknowledged yet get up to a second first, which PPSSPP does not do.
- Sockets are bound to the VPN address only, so nothing else can reach the game. IPv4 only, as the protocol is.
- MHForever's own message about swapped equipment is not sent there: PPSSPP would hand it to the game.

The connection to the server starts from the same address: the server tells the others where it came from. For that,
`third_party/aemu_postoffice/client/sock_impl_linux.c` can take its socket from a callback (`native_set_socket_source`).

## 3. The VPN without root

`mhf-vpn` (`platforms/psp/vpn`), started by the game, makes a user and a network namespace, which any user may do, and runs
OpenVPN in it:

    game <-- sockets --> [ namespace: OpenVPN, tun ] <-- 127.0.0.1 --> carrier (outside) <--> VPN server

- In the namespace OpenVPN may make its interface and has nothing else: the computer's interfaces, routes, DNS and
  firewall are never touched, and no other program's traffic uses the VPN. What the server pushes (`redirect-gateway`,
  DNS) is ignored.
- The namespace has no way out, so a second process of `mhf-vpn`, left outside, carries OpenVPN's own packets between
  127.0.0.1 in the namespace and the VPN server (UDP or TCP, as the file says).
- The game asks `mhf-vpn` for each socket and gets it over a Unix socket: a socket stays in the namespace it was made in
  (`VpnNetwork` in `host_network.cpp`; the messages are listed at the top of `vpn/main.cpp`).
- When the game ends, also by a crash, its end of that connection closes and the VPN goes down.
- The certificate file is read by `profile.cpp`, which keeps a list of known settings and drops the rest, so a file cannot
  run a program, write a file or change the user. OpenVPN gets the result from memory: the private key is in no temporary
  file. The launcher's copy (`vpn.ovpn` in its data folder) can be read by the user alone.
- A lost connection comes back by itself. Several `remote` lines are tried in turn. A certificate the server refuses, or
  one OpenVPN ends over at once three times, is given up with a message.
- When the VPN comes back with another address, the server and the players still have the old one: the link logs in
  again (`HostNetwork::generation`).

It needs unprivileged user namespaces and `/dev/net/tun`. A system that forbids them gets a message, and the player can
run the VPN themselves.

OpenVPN is the one built with `-DMHF_BUNDLED_OPENVPN=ON` (`mhf-openvpn`, next to the games), else the system's
`openvpn`. It is a separate program under the GPL version 2 (`THIRD_PARTY.md`), pinned by version and SHA-256 in
`platforms/psp/vpn/CMakeLists.txt`; its licence and where its source is go next to it. `scripts/package_release.py --vpn
<folder>` puts `mhf-vpn` and `mhf-openvpn` in the Linux archive; without the option an archive has neither, and the
player is told to connect the VPN themselves.

## 4. Where it is

| Part | Files |
|---|---|
| The server's name, address, connection and messages for the player | `platforms/psp/runtime/src/vpn_server.*` |
| Sockets without a relay | `platforms/psp/runtime/src/direct_sockets.*`, the interface in `adhoc_sockets.hpp` |
| The network the sockets come from: the computer's own, or the game's VPN | `platforms/psp/runtime/src/host_network.*` |
| Choosing the server, starting the VPN early, changing server in the game | `platforms/psp/runtime/src/hle_net.cpp` (`keep_vpn_server`, `make_sockets`, `apply_server`), `adhoc_link_aemu.cpp` |
| The VPN helper, and the reader of certificate files | `platforms/psp/vpn/main.cpp`, `profile.*` |
| The notice and the Online tab of the game's menu | `platforms/psp/frontend/psp_frontend.cpp` (`watch_network`) |
| Launcher: the settings `vpnHost` and `vpnCertificate`, the kept certificate | `launcher/native/launcher.cpp` (`set_vpn_certificate`, `plan_launch`), `launcher/ui/src/OnlineSettings.tsx` |

The game program's options: `--adhoc-server vpn [--vpn-profile <file.ovpn>] [--vpn-host
<address[:port]>]` (a computer that is itself named `vpn` is `vpn:27312`). Without a file, the computer's own
network is used (the player runs the VPN). Without an address, the
VPN's gateway is taken for the server, a guess that the real network may not bear out. `Runtime::start_adhoc_network`
starts the VPN while the game loads: it takes some seconds, and the Gathering Hall gives up after 15.

For developers: `MHF_VPN_HELPER` and `MHF_OPENVPN` name another `mhf-vpn` and another OpenVPN than the ones next to the
game. `[vpn]` and `[openvpn]` lines on the game's standard error say what the VPN does.

## 5. Which networks

Any network works that is:

- **OpenVPN**, with a certificate file that holds its certificates and key and asks for no password (`profile.cpp` lists
  the settings kept). Another kind of VPN needs another `HostNetwork`; with the player's own VPN (no file given), any
  kind will do.
- **An ad hoc server of the aemu kind** (PPSSPP's) on the VPN, **without a relay**, whose players reach each other's
  VPN addresses.

The server of the tests (`platforms/psp/tests/vpn_server`) is such a network and nothing more. On HunsterVerse the
certificate comes by e-mail after signing up on its website and activating the account on its Discord, and `!ip` there
gives the server's address for each game.

To offer a network by name, give it a choice in the launcher (`OnlineSettings.tsx`, `servers.ts`) that fills in the
address.

## 6. Tests

- `psp_direct_sockets`: two players with each other, and with plain UDP and TCP sockets in PPSSPP's place.
- `psp_vpn_profile`: what is kept of a certificate file.
- The launcher's test: the address is checked, the certificate has to be one and is kept for this user alone.
- `psp_vpn_server`, through `platforms/psp/tests/vpn_server/run.sh <folder of test_vpn_server> <mhf-vpn>
  [mhf-openvpn]` (Docker; skipped by `ctest`, which has no server): a network with a real OpenVPN server and an ad hoc
  server that follows PPSSPP's. Two players bring their VPN up as a normal user, log in, meet in a group, and exchange
  datagrams (to 4,000 bytes) and a stream; then one of them does the same through the PSP's own calls. UDP and TCP,
  `subnet` and `net30` [passes, 2027-01-02].
- **The real game**, Monster Hunter Freedom (Europe, ULES00318), two copies on one computer, each with its own certificate,
  against the same test network. Each brought its VPN up by itself at the start. They met in the Online Gathering Hall, one
  posted a quest and the other joined it from the board, and they left on it together: each saw the other move. The quest
  went on after the VPN server was frozen for 12 seconds. Not played: a whole hunt, or the return to the hall
  [played by script, 2027-01-01].

## 7. Not verified, and limits

- **A real network**: HunsterVerse needs a member's certificate; and Freedom Unite itself, or a real PPSSPP, on the other
  end. What its certificate file and server look like is taken from its public guides
  (hunstermonter.net, read 2027-01-02): PPSSPP 1.16.6 with port offset 0, and "HunsterVerse will not route your
  connection; it will only establish P2P connection with others", which is a server without a relay.
- **Windows, macOS and Android**: built and tested on Linux only. There the new code is the server choice with the
  player's own VPN, and `DirectSockets` on the system's sockets; none of it has been compiled or run on those systems.
- One certificate and one server address are kept, for all PSP games: a player of two networks, or of a network with a
  server for each game (HunsterVerse), enters them again when changing.
- A certificate that asks for a name and password, or whose key has a password, is refused: the game has nowhere to ask.
