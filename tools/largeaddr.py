"""Mark a 32-bit Windows program as able to use addresses over 2 GB (IMAGE_FILE_LARGE_ADDRESS_AWARE): 64-bit
Windows then gives it 4 GB of address space, not 2. zig's linker has no option for it.
    python tools/largeaddr.py <exe>
"""
import struct
import sys

with open(sys.argv[1], "r+b") as f:
    f.seek(0x3C)
    pe = struct.unpack("<I", f.read(4))[0]
    f.seek(pe)
    if f.read(4) != b"PE\0\0":
        sys.exit(f"{sys.argv[1]}: not a Windows program")
    f.seek(pe + 22)  # the file header's Characteristics
    flags = struct.unpack("<H", f.read(2))[0]
    f.seek(pe + 22)
    f.write(struct.pack("<H", flags | 0x20))
