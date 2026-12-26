"""Builds RadialCommandMod.mcmod for LeviLauncher Android next to the built library, and checks it."""
import json
import re
import struct
import sys
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ALLOWED = {"libandroid.so", "liblog.so", "libdl.so", "libc.so", "libm.so", "libpreloader.so"}

root = Path(__file__).resolve().parents[1]
lib = Path(sys.argv[1]).resolve()
target = (root / "src/Target.hpp").read_text(encoding="utf-8")
[game] = re.findall(r'MinecraftVersion\[\]\s*= "([0-9.]+)";', target)
[version] = re.findall(r'ModVersion\[\]\s*= "([0-9A-Za-z.\-]+)";', target)


def needed_libraries(elf):
    """DT_NEEDED names, after checking that this is an ARM64 library with 16 KiB pages (Android 15+)."""
    if elf[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<HH", elf, 16) != (3, 0xB7):
        raise ValueError("Expected a little-endian ARM64 shared library")
    phoff, = struct.unpack_from("<Q", elf, 32)
    phentsize, phnum = struct.unpack_from("<HH", elf, 54)
    loads, dynamic = [], None
    for i in range(phnum):
        kind, _, offset, vaddr, _, filesz, _, align = struct.unpack_from("<IIQQQQQQ", elf, phoff + i * phentsize)
        if kind == 1:
            loads.append((offset, vaddr, filesz))
            if align < 0x4000 or offset % align != vaddr % align:
                raise ValueError(f"PT_LOAD is not aligned to 16 KiB: {align:#x}")
        elif kind == 2:
            dynamic = (offset, filesz)
    names, strtab = [], None
    for at in range(dynamic[0], sum(dynamic), 16):
        tag, value = struct.unpack_from("<qQ", elf, at)
        if tag == 1:
            names.append(value)
        elif tag == 5:
            strtab = value
    base = next(o + strtab - v for o, v, s in loads if v <= strtab < v + s)
    return {elf[base + n:elf.index(b"\0", base + n)].decode() for n in names}


elf = lib.read_bytes()
if extra := needed_libraries(elf) - ALLOWED:
    raise ValueError(f"Unexpected dependencies: {extra}")
for text in (b"PLGetModRegistration\0", game.encode() + b"\0", version.encode()):
    if text not in elf:
        raise ValueError(f"{text!r} is missing from {lib.name}: rebuild it")
for private in (rb"C:\Users", b"C:/Users", Path.home().name.encode()):
    if private in elf:
        raise ValueError(f"{lib.name} contains a local path")

manifest = dict(type="preload-native", name="RadialCommandMod", author="sh-ayu",
                description="Hold and flick to run commands and quick chat, with presets that follow the server.",
                version=version, minecraft_versions=[game], entry=lib.name,
                icon="icon.png", overwrite_files=["icon.png", "LICENSE", "NOTICE.toolchain", "THIRD_PARTY_NOTICES.md"],
                overwrite_folders=[])
entries = {"manifest.json": json.dumps(manifest, indent=2).encode(), lib.name: elf,
           "icon.png": (root.parent / "assets/icon.png").read_bytes(),
           "LICENSE": (root.parent / "LICENSE").read_bytes(),
           "NOTICE.toolchain": (Path(sys.argv[2]) / "NOTICE.toolchain").read_bytes(),
           "THIRD_PARTY_NOTICES.md": (root / "THIRD_PARTY_NOTICES.md").read_bytes()}
path = lib.parent / "RadialCommandMod.mcmod"
with ZipFile(path, "w", ZIP_DEFLATED) as archive:
    for name, data in entries.items():
        archive.writestr(ZipInfo(name, (2026, 12, 26, 0, 0, 0)), data, compress_type=ZIP_DEFLATED)
with ZipFile(path) as archive:
    if archive.testzip() or any(archive.read(n) != d for n, d in entries.items()):
        raise ValueError(f"{path} is damaged")
print(f"{path}: RadialCommandMod {version} for Minecraft {game}, needs {sorted(needed_libraries(elf))}")
