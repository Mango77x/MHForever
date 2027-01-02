#!/usr/bin/env python3
"""A small ad hoc server without a relay, for tests: it does what the one in PPSSPP does, down to throwing out a player who
asks for something out of turn (scans or joins while in a group, leaves without one). usage: adhoc_server.py <address>"""

import socketserver
import struct
import sys
import threading

LOGIN, CONNECT, DISCONNECT, SCAN, SCAN_COMPLETE, BSSID, CHAT = 1, 2, 3, 4, 5, 6, 7
lock = threading.Lock()
groups = {}  # (game, group name) -> players, the founder first


class Player(socketserver.BaseRequestHandler):
    key = None

    def read(self, size):
        data = b""
        while len(data) < size:
            part = self.request.recv(size - len(data))
            if not part:
                raise ConnectionError
            data += part
        return data

    def leave(self):
        members = groups[self.key]
        members.remove(self)
        for other in members:
            other.request.sendall(struct.pack("<B4s", DISCONNECT, self.ip))
        if not members:
            del groups[self.key]
        self.key = None

    def introduce(self, other):
        other.request.sendall(struct.pack("<B128s6s4s", CONNECT, self.name, self.mac, self.ip))

    def serve(self):
        self.request.settimeout(15)  # PPSSPP's server waits as long for a ping
        self.ip = bytes(map(int, self.client_address[0].split(".")))
        if self.read(1)[0] != LOGIN:
            return "no login"
        self.mac, self.name, self.game = struct.unpack("<6s128s9s", self.read(143))
        print(f"{self.client_address[0]}: login", flush=True)
        while True:
            opcode = self.read(1)[0]
            if opcode == 0:
                continue
            if opcode == CONNECT:
                name = self.read(8)
                with lock:
                    if self.key is not None:
                        return "joined while in a group"
                    self.key = (self.game, name)
                    members = groups.setdefault(self.key, [])
                    for other in members:
                        self.introduce(other)
                        other.introduce(self)
                    members.append(self)
                    self.request.sendall(struct.pack("<B6s", BSSID, members[0].mac))
            elif opcode == DISCONNECT:
                with lock:
                    if self.key is None:
                        return "left without a group"
                    self.leave()
            elif opcode == SCAN:
                with lock:
                    if self.key is not None:
                        return "scanned while in a group"
                    for (game, name), members in groups.items():
                        if game == self.game:
                            self.request.sendall(struct.pack("<B8s6s", SCAN, name, members[0].mac))
                    self.request.sendall(bytes([SCAN_COMPLETE]))
            elif opcode == CHAT:
                text = self.read(64)
                with lock:
                    for other in groups.get(self.key, []):
                        if other is not self:
                            other.request.sendall(struct.pack("<B64s128s", CHAT, text, self.name))
            else:
                return f"unknown request {opcode}"

    def handle(self):
        try:
            print(f"{self.client_address[0]}: THROWN OUT: {self.serve()}", flush=True)
        except OSError as error:
            print(f"{self.client_address[0]}: gone {error}", flush=True)
        with lock:
            if self.key is not None:
                self.leave()


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == "__main__":
    with Server((sys.argv[1], 27312), Player) as server:
        server.serve_forever()
