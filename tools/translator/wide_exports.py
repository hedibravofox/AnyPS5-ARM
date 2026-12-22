"""Writes the stack layouts of engine exports whose arguments do not all fit in AAPCS64 registers.

    python3 tools/translator/wide_exports.py <engine tree> <guest import list> <output .inc>

A guest passes arguments past the sixth integer one in 8-byte System V stack slots; Apple arm64 puts
integer arguments past the eighth on the stack at their natural size and alignment. For each export
the guest imports with more than eight integer parameters, the table lists the byte sizes of those
stack parameters so the translator runtime can repack them (runtime/Runtime.cpp)."""
import pathlib
import re
import sys

ENGINE, IMPORTS, OUTPUT = (pathlib.Path(argument) for argument in sys.argv[1:4])
sys.path.insert(0, str(ENGINE / "core/relinker/relinker/tests/macos"))
import guesttools

SIZES = {"uint8_t": 1, "int8_t": 1, "bool": 1, "char": 1, "unsigned char": 1, "uint16_t": 2, "int16_t": 2, "char16_t": 2, "short": 2,
         "uint32_t": 4, "int32_t": 4, "int": 4, "unsigned": 4, "unsigned int": 4, "uint64_t": 8, "int64_t": 8, "size_t": 8, "long": 8,
         "unsigned long": 8, "long long": 8, "unsigned long long": 8, "uintptr_t": 8, "intptr_t": 8}
DEFINITION = re.compile(r"APS5_VABI\s+(\w+)\s*\(([^)]*)\)\s*(?:noexcept\s*)?\{")


def size_of(parameter):
    if "*" in parameter or "&" in parameter:
        return 8
    words = re.sub(r"\b(const|volatile|std::)\b|std::", " ", parameter).split()
    for count in (3, 2, 1):
        if len(words) > count and " ".join(words[:count]) in SIZES:
            return SIZES[" ".join(words[:count])]
    raise SystemExit(f"unknown parameter type: {parameter}")


imports = {line.strip().lstrip("_") for line in IMPORTS.read_text().splitlines() if line.strip()}
rows = {}
for path in sorted((ENGINE / "core/libs/prx").rglob("*.cpp")):
    if "/tests/" in str(path):
        continue
    for match in DEFINITION.finditer(path.read_text(errors="ignore")):
        name, parameters = match.group(1), " ".join(match.group(2).split())
        if not parameters or parameters == "void" or "..." in parameters or name in rows:
            continue
        nid = guesttools.nid(name)
        if nid not in imports:
            continue
        split = [part.strip() for part in parameters.split(",")]
        if any(re.match(r"(const\s+)?(float|double)\b", part) and "*" not in part for part in split):
            continue
        if len(split) > 8:
            rows[name] = (nid, [size_of(part) for part in split[8:]])
with OUTPUT.open("w") as out:
    for name, (nid, sizes) in sorted(rows.items()):
        out.write(f'{{"{nid}", {{{", ".join(map(str, sizes))}}}, {len(sizes)}}},\n')
print(f"{len(rows)} wide exports written to {OUTPUT}")
