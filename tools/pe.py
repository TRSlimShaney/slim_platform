"""Minimal PE image and COFF object readers (no dependencies)."""
import struct


class Pe:
    """A PE image: its sections, read by virtual address."""

    def __init__(self, path_or_data):
        self.data = path_or_data if isinstance(path_or_data, (bytes, bytearray)) else open(path_or_data, "rb").read()
        d = self.data
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        self.pe = pe
        nsec = struct.unpack_from("<H", d, pe + 6)[0]
        optsz = struct.unpack_from("<H", d, pe + 20)[0]
        self.opt = pe + 24
        self.base = struct.unpack_from("<I", d, self.opt + 28)[0]
        self.sections = []  # (name, va, virtual size, raw size, raw offset)
        off = self.opt + optsz
        for i in range(nsec):
            o = off + i * 40
            name = d[o:o + 8].rstrip(b"\0").decode("latin1")
            vsize, va, rsz, raw = struct.unpack_from("<IIII", d, o + 8)
            self.sections.append((name, self.base + va, vsize, rsz, raw))
        # (va, raw size, raw offset): what reads use
        self.secs = [(va, rsz, raw) for _, va, _, rsz, raw in self.sections]

    def offset(self, addr):
        """File offset of a virtual address in a section's file data, or None."""
        for va, rsz, raw in self.secs:
            if va <= addr < va + rsz:
                return raw + addr - va
        return None

    def read(self, addr, n):
        """n bytes of the file from a virtual address's offset (fewer only at the end of the file)."""
        o = self.offset(addr)
        if o is None:
            raise ValueError(hex(addr))
        return self.data[o:o + n]

    def read_or_none(self, addr, n):
        try:
            return self.read(addr, n)
        except ValueError:
            return None

    def u32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def data_dir(self, index):
        """(rva, size) of optional-header data directory `index` (1 = imports, 6 = debug)."""
        return struct.unpack_from("<II", self.data, self.opt + 96 + 8 * index)

    def section(self, name):
        return next((s for s in self.sections if s[0] == name), None)

    def imports(self):
        """{IAT slot address: imported function name, or '#ordinal'}."""
        d = self.data

        def off(rva):
            return self.offset(self.base + rva)

        def cstr(o):
            return d[o:d.index(b"\0", o)].decode("latin1")

        out = {}
        o = off(self.data_dir(1)[0])
        while True:
            olt, _, _, name, iat = struct.unpack_from("<5I", d, o)
            if name == 0:
                break
            k = 0
            while True:
                v = struct.unpack_from("<I", d, off(olt or iat) + 4 * k)[0]
                if not v:
                    break
                out[self.base + iat + 4 * k] = cstr(off(v) + 2) if not v & 0x80000000 else f"#{v & 0xFFFF}"
                k += 1
            o += 20
        return out


class Coff:
    """Minimal COFF .obj reader: sections, relocations and symbols."""

    def __init__(self, path):
        d = open(path, "rb").read()
        nsec = struct.unpack_from("<H", d, 2)[0]
        symptr, nsym = struct.unpack_from("<II", d, 8)
        optsz = struct.unpack_from("<H", d, 16)[0]
        strtab = symptr + nsym * 18
        self.sections = []
        for i in range(nsec):
            o = 20 + optsz + i * 40
            name = d[o:o + 8].rstrip(b"\0").decode("latin1")
            size, rawptr, relptr = struct.unpack_from("<III", d, o + 16)
            nrel = struct.unpack_from("<H", d, o + 32)[0]
            relocs = []
            for r in range(nrel):
                va, sym, typ = struct.unpack_from("<IIH", d, relptr + r * 10)
                relocs.append((va, sym, typ))
            self.sections.append((name, d[rawptr:rawptr + size] if rawptr else b"", relocs))
        self._data, self._symptr = d, symptr
        self._linenos = []  # per section: (pointer, count) of its COFF line numbers
        for i in range(nsec):
            o = 20 + optsz + i * 40
            self._linenos.append((struct.unpack_from("<I", d, o + 28)[0], struct.unpack_from("<H", d, o + 34)[0]))
        self.symbols = {}  # name -> (section index 1-based, value)
        self.symnames = {}
        self.symvals = {}  # symbol index -> (section index 1-based, value), every defined symbol
        i = 0
        while i < nsym:
            o = symptr + i * 18
            raw = d[o:o + 8]
            if raw[:4] == b"\0\0\0\0":
                so = strtab + struct.unpack_from("<I", raw, 4)[0]
                name = d[so:d.index(b"\0", so)].decode("latin1")
            else:
                name = raw.rstrip(b"\0").decode("latin1")
            value, secno, _typ, cls, naux = struct.unpack_from("<IhHBB", d, o + 8)
            self.symnames[i] = name
            if secno > 0:
                self.symvals[i] = (secno, value)
            if cls == 2 and secno > 0:  # external, defined
                self.symbols[name] = (secno, value)
            i += 1 + naux

    def function(self, name):
        """(code, [(offset, symbol)]) of a defined function by its C name, or None. The code runs to
        the end of its section (each function has its own under /Gy)."""
        for cand in (name, "_" + name):
            if cand in self.symbols:
                break
        else:
            # __fastcall is @name@N, __stdcall (WINAPI callbacks) is _name@N
            cand = next((s for s in self.symbols
                         if s.startswith("@" + name + "@") or s.startswith("_" + name + "@")), None)
            if cand is None:
                return None
        secno, value = self.symbols[cand]
        _, data, relocs = self.sections[secno - 1]
        rel = Relocs((va - value, self.symnames.get(sym, "?")) for va, sym, _ in relocs if va >= value)
        for va, sym, typ in relocs:
            # DIR32 to a label in the function's own section: a jump table, its entries and the
            # code's references to it. Record where each points, relative to the function.
            sv = self.symvals.get(sym)
            if va >= value and typ == 6 and sv is not None and sv[0] == secno and va + 4 <= len(data):
                rel.targets[va - value] = sv[1] + struct.unpack_from("<i", data, va)[0] - value
            nm = self.symnames.get(sym, "")
            if va >= value and nm.startswith("??_C@") and sv is not None:
                sdata = self.sections[sv[0] - 1][1]
                wide = nm.startswith("??_C@_1")
                end = sv[1]
                while end + (2 if wide else 1) <= len(sdata) and sdata[end:end + (2 if wide else 1)].strip(b"\0"):
                    end += 2 if wide else 1
                rel.strings[nm] = bytes(sdata[sv[1]:end + (2 if wide else 1)])
        return data[value:], rel

    def lines(self, name):
        """[(offset in the function, source line)] from the COFF line numbers (VC6 writes them under
        /ZI, /Zi, /Z7 and /Zd), or [] if the object has none for that function. Each record is
        relative to the line its `.bf` symbol gives (the opening brace)."""
        cand = next((c for c in (name, "_" + name) if c in self.symbols), None)
        if cand is None:
            cand = next((s for s in self.symbols if s.startswith("@" + name + "@") or s.startswith("_" + name + "@")), None)
        if cand is None:
            return []
        secno, value = self.symbols[cand]
        ptr, n = self._linenos[secno - 1]
        d, symptr = self._data, self._symptr
        out, base = [], None
        for k in range(n):
            va, ln = struct.unpack_from("<IH", d, ptr + k * 6)
            if ln == 0:  # a function's first record: va is its symbol index; .bf follows its aux records
                if self.symnames.get(va) != cand:
                    base = None
                    continue
                # the function's aux record names its .bf (TagIndex); under /ZI that isn't the symbol
                # after it (COMDAT objects list each .bf elsewhere), so don't assume it follows
                bf = struct.unpack_from("<I", d, symptr + (va + 1) * 18)[0]
                if self.symnames.get(bf) != ".bf":
                    bf = va + 1 + d[symptr + va * 18 + 17]
                base = struct.unpack_from("<H", d, symptr + (bf + 1) * 18 + 4)[0]
                continue
            if base is not None and va >= value:
                out.append((va - value, base + ln))
        return out


class Relocs(list):
    """[(offset, symbol)] as before, plus `targets`: {offset: function-relative offset} for the
    relocations that point into the function itself (jump tables and their entries)."""

    def __init__(self, items=()):
        super().__init__(items)
        self.targets = {}
        self.strings = {}  # string literal symbol (??_C@...) -> its bytes, terminator included


class Image:
    """A lenient PE reader for the reference exes (arcade, MAT3): sections as
    (name, va, size, raw offset, raw size), with size = max(virtual, raw). Reads past a section's
    file data are clipped or None instead of raising. `base` overrides the header's image base."""

    def __init__(self, path_or_data, base=None):
        p = Pe(path_or_data)
        self.d = p.data
        self.base = p.base if base is None else base
        self.secs = [(name, self.base + va - p.base, max(vs, rs), raw, rs)
                     for name, va, vs, rs, raw in p.sections]

    def sec(self, name):
        return next(s for s in self.secs if s[0] == name)

    def sec_bytes(self, name):
        """A section's file data."""
        s = self.sec(name)
        return self.d[s[3]:s[3] + s[4]]

    def find(self, va):
        for s in self.secs:
            if s[1] <= va < s[1] + s[2]:
                return s
        return None

    def read(self, va, n):
        """Up to n bytes at va, clipped to the section's file data; None outside it."""
        s = self.find(va)
        if not s or va - s[1] >= s[4]:
            return None
        o = s[3] + va - s[1]
        return self.d[o:o + min(n, s[4] - (va - s[1]))]

    def string(self, va):
        """A printable NUL-terminated string of at least 3 characters that starts at va, or None."""
        b = self.read(va, 256)
        if not b:
            return None
        z = b.find(b"\0")
        if z < 3:
            return None
        t = b[:z]
        if sum(32 <= c < 127 or c in (9, 10, 13) for c in t) < len(t):
            return None
        # strings start on their own: the byte before is NUL, or the address is 4-aligned
        prev = self.read(va - 1, 1)
        if va & 3 and prev not in (b"\0", None):
            return None
        return t.decode("latin1")
