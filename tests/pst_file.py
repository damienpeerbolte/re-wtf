"""Writes small Outlook data files, following [MS-PST], to test the import with."""
import re, struct, pathlib

SOURCE = (pathlib.Path(__file__).parent.parent / "host/mail/pst.cpp").read_text(encoding="utf-8")


def table(name):
    return [int(n) for n in re.findall(r"\d+", re.search(name + r"\[256\] = \{(.*?)\}", SOURCE, re.S)[1])]


PERMUTE, SWAP, RESTORE = table("kPermute"), table("kSwap"), table("kRestore")
STRING, BINARY, NUMBER, TIME, OBJECT = 0x1f, 0x102, 0x03, 0x40, 0x0d


class PstFile:
    def __init__(self, coding=1, wide=True):
        self.coding, self.wide = coding, wide
        self.string = STRING if wide else 0x1e
        self.data = bytearray(0x4400)
        self.blocks, self.nodes, self.next = [], {}, 0
        self.inside = {0x122: ([], [])}  # folders and messages in a folder
        self.names = {}
        self.count = 0x400

    def number(self, value):
        return struct.pack("<Q" if self.wide else "<I", value)

    def text(self, value):
        return value.encode("utf-16-le") if self.wide else value.encode("cp1252")

    # Blocks

    def block(self, data, internal=False):
        self.next += 4
        bid = self.next | (2 if internal else 0)
        plain = data
        if not internal and self.coding == 1:
            data = bytes(PERMUTE[b] for b in data)
        elif not internal and self.coding == 2:
            w, out = (bid ^ bid >> 16) & 0xffff, bytearray()
            for b in data:
                b = PERMUTE[(b + w) & 255]
                b = SWAP[(b + (w >> 8)) & 255]
                b = RESTORE[(b - (w >> 8)) & 255]
                out.append((b - w) & 255)
                w = w + 1 & 0xffff
            data = bytes(out)
        trailer = 16 if self.wide else 12
        whole = (len(data) + trailer + 63) // 64 * 64
        assert whole <= 8192
        place = len(self.data)
        end = struct.pack("<HHIQ", len(plain), 0, 0, bid) if self.wide else struct.pack("<HHII", len(plain), 0, bid, 0)
        self.data += data + bytes(whole - len(data) - trailer) + end
        self.blocks.append((bid, place, len(plain)))
        return bid

    def tree(self, data):
        most = 8176 if self.wide else 8180
        ids = [self.block(data[i:i + most]) for i in range(0, len(data), most)] or [self.block(b"")]
        if len(ids) == 1:
            return ids[0]
        head = struct.pack("<BBHI", 1, 1, len(ids), len(data))
        return self.block(head + b"".join(map(self.number, ids)), True)

    def under(self, nodes):
        if not nodes:
            return 0
        head = struct.pack("<BBH", 2, 0, len(nodes)) + (bytes(4) if self.wide else b"")
        return self.block(head + b"".join(self.number(n) + self.number(d) + self.number(s) for n, (d, s) in sorted(nodes.items())), True)

    # What is inside a node

    def heap(self, kind, items, root):
        data, places = bytearray(12), []
        for item in items:
            places.append(len(data))
            data += item
        places.append(len(data))
        data += bytes(len(data) % 2)
        struct.pack_into("<HBBI", data, 0, len(data), 0xec, kind, root)
        data += struct.pack("<HH", len(items), 0) + b"".join(struct.pack("<H", p) for p in places)
        return self.tree(bytes(data))

    def properties(self, values, nodes=None):
        nodes, items, records = dict(nodes or {}), [b"", b""], b""
        for tag, (kind, value) in sorted(values.items()):
            if isinstance(value, bytes):
                if len(value) > 1000:
                    where = 0x8000 + 0x20 * len(nodes) + 0x1f
                    nodes[where] = (self.tree(value), 0)
                else:
                    items.append(value)
                    where = len(items) << 5
                value = where
            records += struct.pack("<HHI", tag, kind, value)
        items[0] = struct.pack("<BBBBI", 0xb5, 2, 6, 0, 2 << 5)
        items[1] = records
        return self.heap(0xbc, items, 1 << 5), self.under(nodes)

    def rows(self, ids, columns=(), rows=()):
        """Columns of four bytes, that hold a number or a place in the heap."""
        items = [b""] * 4
        width = 8 + 4 * len(columns)
        tags = [0x67f20003, 0x67f30003, *columns]
        info = struct.pack("<BB4H3I", 0x7c, len(tags), width, width, width, width + 1, 2 << 5, 4 << 5 if ids else 0, 0)
        info += b"".join(struct.pack("<IHBB", tag, i * 4, 4, i) for i, tag in enumerate(tags))
        matrix = b""
        for i, one in enumerate(ids):
            matrix += struct.pack("<II", one, 1)
            for value in rows[i] if rows else ():
                if isinstance(value, bytes):
                    items.append(value)
                    value = len(items) << 5
                matrix += struct.pack("<I", value)
            matrix += b"\xff"
        size = 4 if self.wide else 2
        items[0] = info
        items[1] = struct.pack("<BBBBI", 0xb5, 4, size, 0, 3 << 5 if ids else 0)
        items[2] = b"".join(struct.pack("<I" + "IH"[not self.wide], one, i) for i, one in enumerate(ids))
        items[3] = matrix
        return self.heap(0x7c, items, 1 << 5), 0

    # Mail

    def folder(self, name, parent=0x122):
        self.count += 1
        one = self.count << 5 | 2
        self.inside[one] = ([], [])
        self.names[one] = name
        self.inside[parent][0].append(one)
        return one

    def item(self, subject, sender, date, kind="IPM.Note", prefix="", text="", html="", rtf=b"", read=False, flagged=False, to=(), identifier="",
             files=(), inner=None):
        string = lambda value: (self.string, self.text(value))
        if prefix:
            subject = "\x01" + chr(len(prefix) + 1) + subject
        values = {0x1a: string(kind), 0x37: string(subject), 0x42: string(sender[0]), 0x65: string(sender[1]),
                  0xe06: (TIME, struct.pack("<Q", (date + 11644473600) * 10 ** 7)), 0xe07: (NUMBER, int(read)), 0x3ffd: (NUMBER, 1252)}
        if text: values[0x1000] = string(text)
        if html: values[0x1013], values[0x3fde] = (BINARY, html.encode()), (NUMBER, 65001)
        if rtf: # one long run of letters is a valid way to compress
            packed = b"".join(b"\0" + rtf[i:i + 8] for i in range(0, len(rtf), 8))
            values[0x1009] = (BINARY, struct.pack("<4I", len(packed) + 12, len(rtf), 0x75465a4c, 0) + packed)
        if flagged: values[0x1090] = (NUMBER, 2)
        if identifier: values[0x1035] = string(identifier)
        nodes = {}
        if to:
            tags = [0x0c150003, 0x30010000 | self.string, 0x30030000 | self.string]
            nodes[0x692] = self.rows(list(range(len(to))), tags, [(role, self.text(name), self.text(address)) for name, address, role in to])
        for i, (name, data, content) in enumerate(files):
            more = {0x3707: string(name), 0x3705: (NUMBER, 1), 0x3701: (BINARY, data)}
            if content: more[0x3712] = string(content)
            nodes[(i + 1) << 5 | 5] = self.properties(more)
        if inner:
            object = struct.pack("<II", 0x24, 0)
            nodes[99 << 5 | 5] = self.properties({0x3701: (OBJECT, object), 0x3705: (NUMBER, 5), 0x3001: string("Inside")}, {0x24: inner})
        return self.properties(values, nodes)

    def message(self, folder, *words, **more):
        self.count += 1
        one = self.count << 5 | 4
        self.nodes[one] = self.item(*words, **more)
        self.inside[folder][1].append(one)

    # The file

    def index(self, entries, kind, level=0):
        info, word = (488, 8) if self.wide else (496, 4)
        size = len(entries[0][1])
        most = min(info // size, 6)  # small pages make more levels
        pages = []
        for i in range(0, len(entries), most):
            part = entries[i:i + most]
            self.data += bytes(-len(self.data) % 512)
            place = len(self.data)
            self.next += 4
            page = b"".join(entry for _, entry in part).ljust(info, b"\0") + bytes([len(part), info // size, size, level])
            page = page.ljust(496 if self.wide else 500, b"\0") + bytes([kind, kind])
            self.data += page.ljust(512, b"\0")
            pages.append((part[0][0], self.number(part[0][0]) + self.number(self.next) + self.number(place)))
        return struct.unpack("<Q" if self.wide else "<I", pages[0][1][2 * word:])[0] if len(pages) == 1 else self.index(pages, kind, level + 1)

    def build(self):
        for one, (folders, messages) in self.inside.items():
            base = one & ~0x1f
            self.nodes[one] = self.properties({0x3001: (self.string, self.text(self.names.get(one, "")))})
            self.nodes[base | 0x0d] = self.rows(folders)
            self.nodes[base | 0x0e] = self.rows(messages)
        entry = bytes(16) + struct.pack("<II", 0, 0x122)
        self.nodes[0x21] = self.properties({0x35e0: (BINARY, entry[:20] + struct.pack("<I", 0x122))})
        nodes = [(n, self.number(n) + self.number(d) + self.number(s) + bytes(8 if self.wide else 4)) for n, (d, s) in sorted(self.nodes.items())]
        node_root = self.index(nodes, 0x81)
        blocks = [(b, self.number(b) + self.number(p) + struct.pack("<HH", c, 2) + bytes(4 if self.wide else 0)) for b, p, c in sorted(self.blocks)]
        block_root = self.index(blocks, 0x80)
        struct.pack_into("<4sI2sH", self.data, 0, b"!BDN", 0, b"SM", 23 if self.wide else 14)
        struct.pack_into("<Q" if self.wide else "<I", self.data, 224 if self.wide else 188, node_root)
        struct.pack_into("<Q" if self.wide else "<I", self.data, 240 if self.wide else 196, block_root)
        self.data[512 if self.wide else 460] = 0x80
        self.data[513 if self.wide else 461] = self.coding
        return bytes(self.data)
