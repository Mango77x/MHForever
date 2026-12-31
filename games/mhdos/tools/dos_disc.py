"""The player's disc image as the recompiler needs it: the program, the code modules in DATA.BIN, and an ELF of each."""
import hashlib
import struct

MODULES = 12  # in DATA.BIN's second archive; the last one is a test the game never loads
CODE_MODULES = range(1, 12)


class Module:
    """A piece of code the game loads over others: a header of 0x40 bytes ("MWo3"), its code, its data."""

    def __init__(self, number, data):
        magic, index, self.address, self.text, self.initialized, self.zeroed = struct.unpack_from("<4s5I", data)
        if magic != b"MWo3" or index != number:
            raise ValueError(f"DATA.BIN's module {number} is not where it should be")
        self.number, self.data = number, data
        self.end = self.address + self.text  # of its code


class Disc:
    def __init__(self, path):
        self.file = open(path, "rb")
        files = self._root()
        self.program = self._read(*files["SLPM_662.80"])
        self.data_bin = files["DATA.BIN"][0]
        archives = struct.unpack("<4I", self._read(self.data_bin + 8, 16))
        base = self.data_bin + archives[2]
        places = struct.unpack(f"<{2 * MODULES}I", self._read(base + 8, 8 * MODULES))
        self.modules = {n: Module(n, self._read(base + places[2 * n - 2], places[2 * n - 1])) for n in CODE_MODULES}

    def _read(self, at, size):
        self.file.seek(at)
        return self.file.read(size)

    def _root(self):
        """name -> (offset, size) of the files in the image's root folder (ISO 9660)."""
        volume = self._read(16 * 2048, 2048)
        if volume[1:6] != b"CD001":
            raise ValueError("this is not a disc image")
        sector, size = struct.unpack_from("<I", volume, 158)[0], struct.unpack_from("<I", volume, 166)[0]
        folder, files, at = self._read(sector * 2048, size), {}, 0
        while at < len(folder):
            length = folder[at]
            if not length:  # the rest of a sector
                at = (at // 2048 + 1) * 2048
                continue
            name = folder[at + 33:at + 33 + folder[at + 32]].decode("ascii", "replace").split(";")[0]
            files[name] = (struct.unpack_from("<I", folder, at + 2)[0] * 2048, struct.unpack_from("<I", folder, at + 10)[0])
            at += length
        return files

    def data(self, at, size):
        """A piece of DATA.BIN."""
        return self._read(self.data_bin + at, size)

    def code_sha1(self):
        """As the region files have it (code_overlays): each module's header and code, one after another."""
        return hashlib.sha1(b"".join(m.data[:m.text] for m in self.modules.values())).hexdigest()

    def program_memory(self):
        """(address, bytes) of the program as it is in memory."""
        start, count = struct.unpack_from("<I", self.program, 28)[0], struct.unpack_from("<H", self.program, 44)[0]
        first, memory = None, bytearray()
        for i in range(count):
            kind, offset, address, _, size, _, _, _ = struct.unpack_from("<8I", self.program, start + 32 * i)
            if kind == 1 and size and address < 0x2000000:
                first = address if first is None else first
                memory.extend(bytes(address - first - len(memory)))
                memory += self.program[offset:offset + size]
        return first, bytes(memory)


def module_elf(program, module, code_in_data):
    """An ELF of one module at its own address, for the recompiler. `code_in_data`: the ranges of its data that are code."""
    data, address = module.data, module.address
    pieces = [(address, data[:0x40], 0x40, "hdr", False), (address + 0x40, data[0x40:module.text], module.text - 0x40, "text", True)]
    at = module.end
    for i, (first, last) in enumerate(sorted(code_in_data)):
        pieces.append((at, data[at - address:first - address], first - at, f"data{i}", False))
        pieces.append((first, data[first - address:last - address], last - first, f"patch{i}", True))
        at = last
    end = module.end + module.initialized
    pieces.append((at, data[at - address:end - address], end - at + module.zeroed, "data", False))

    names, name_at = b"\0.shstrtab\0", []
    for piece in pieces:
        name_at.append(len(names))
        names += f".m{module.number}_{piece[3]}".encode() + b"\0"
    programs_at = 52
    sections_at = programs_at + 32 * len(pieces)
    names_at = sections_at + 40 * (len(pieces) + 2)
    offsets, at = [], (names_at + len(names) + 0xFFF) & ~0xFFF
    for piece in pieces:
        offsets.append(at)
        at = (at + len(piece[1]) + 0xFFF) & ~0xFFF

    header = bytearray(program[:52])
    flags, = struct.unpack_from("<I", program, 36)
    struct.pack_into("<IIIIHHHHHH", header, 24, address + 0x40, programs_at, sections_at, flags, 52, 32, len(pieces), 40, len(pieces) + 2, 1)
    out = header
    for (where, held, size, _, code), offset in zip(pieces, offsets):
        out += struct.pack("<8I", 1, offset, where, where, len(held), size, 7 if code else 6, 0x10)
    out += bytes(40) + struct.pack("<10I", 1, 3, 0, 0, names_at, len(names), 0, 0, 1, 0)
    for (where, held, _, _, code), offset, name in zip(pieces, offsets, name_at):
        out += struct.pack("<10I", name, 1, 6 if code else 3, where, offset, len(held), 0, 0, 16, 0)
    out += names
    for piece, offset in zip(pieces, offsets):
        out += bytes(offset - len(out)) + piece[1]
    return bytes(out)
