"""Writes the tables the translator runtime uses to call host exports whose arm64 calling convention
differs from the console's.

    python3 tools/translator/host_abi.py <output .c> --build <arm64 engine build dir> [--libraries <name>...] [--report <file>] [--jobs <n>]
    python3 tools/translator/host_abi.py <output .c> --sources <file>... [--report <file>] [--jobs <n>]

Each library source is compiled to LLVM IR for arm64 and for x86-64 with its own build command (or,
with --sources, with plain clang flags), and every exported definition is read on both sides. The
files of --sources are written for both. The libraries only build for arm64, so the x86-64 side
compiles the source as the arm64 build preprocesses it, without its assembly statements, which no
signature depends on. guest_types holds the headers that side reads instead of the engine's: there
libc's X87LongDouble is the compiler's own long double, as in the console's programs. A source that
does not compile on either side ends the run with an error and no table, since a call to an export
missing from the tables gets wrong arguments. Clang has already applied each ABI there: an x86-64
structure argument is split into eightbytes (name.coerce0, name.coerce1) or passed in stack memory
(byval), an arm64 one is a register array, a homogeneous floating-point aggregate or a pointer to a
copy. The two lowerings are paired argument by argument and each side is laid out in registers and
stack slots.

- An export that returns through a hidden result pointer on both sides and has nothing else to
  translate is listed in aps5_hidden_result_exports: the bridge passes rdi as x8.
- An export with any structure argument or result that the two ABIs pass differently gets a plan: a
  marshal function that builds the arm64 registers and stack from the guest's state, and a result
  function that writes the arm64 result back where the guest expects it. aps5_abi_exports lists
  them by NID.
- An 80-bit long double, which the console passes in stack memory and returns in st0 and st1, is
  either a double on arm64 or a 16-byte structure holding the same 80 bits (libc's X87LongDouble).
  The plan converts a double one in an argument, alone or inside a structure; it copies the 80 bits
  of the other into a register pair, or into a copy passed by pointer for a structure made only of
  long doubles. A returned one is read in either form and pushed onto the guest's x87 stack, where
  the translator keeps doubles.
- A variadic export reads its unnamed arguments with a System V va_list over the guest call, since
  Apple arm64 passes them on the stack in a layout that depends on their types. aps5_variadic_exports
  lists each one by NID with the number of integer and vector registers its named arguments take,
  where that list starts.
- Exports the plans cannot express (a floating-point aggregate on the arm64 stack, arguments the
  two sides do not pair, a long double inside a hidden result) are written to the report."""
import argparse
import concurrent.futures
import itertools
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "core/relinker/relinker/tests/macos"))
from nid import nid

DEFINE = re.compile(r'^define (?P<attributes>[^@]*)@"?(?P<name>[\w.$]+)"?\((?P<parameters>.*)\)[^)]*\{$')
TYPE_DEFINITION = re.compile(r'^(?P<name>%[\w.$:"<>, *&()\-]+?) = type (?P<body>.*)$')
LOCAL = {"internal", "private", "hidden", "linkonce", "linkonce_odr", "weak", "weak_odr", "available_externally"}
EXTENDED = {("scalar", "x86_fp80")}
RESULT = re.compile(r"(\{[^}]*\}|\[[^\]]*\]|<[^>]*>|\S+)\s*$")
COERCED = re.compile(r"^(?P<base>.*)\.coerce(?P<index>\d?)\d*$")

GPR_OFFSETS = {"rdi": 56, "rsi": 48, "rdx": 16, "rcx": 8, "r8": 64, "r9": 72, "rax": 0}
GUEST_TYPES = HERE / "guest_types"
CPP_OUTPUT = {"c": "cpp-output", "c++": "c++-cpp-output", "objective-c": "objective-c-cpp-output", "objective-c++": "objective-c++-cpp-output"}
ASSEMBLY_TOKEN = re.compile(r'''\b\d(?:[\w.]|'\w)*|(?:u8|[uUL])?R"(?P<delimiter>[^(\s]*)\(.*?\)(?P=delimiter)"|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\b(?:__asm__|__asm|asm)\b|[():]''', re.S)
ARGUMENT_GPRS = ["rdi", "rsi", "rdx", "rcx", "r8", "r9"]
RSP_OFFSET = 32
XMM_OFFSET = 160
XMM_STRIDE = 32
ST_OFFSET = 688
X87_TOP_OFFSET = 752


class Unsupported(Exception):
    pass


class NotLowered(Exception):
    pass


def tokens(text):
    return re.findall(r'%"[^"]*"|%[\w.$:]+|<\{|\}>|[\[\]{}<>,]|x86_fp80|fp128|ptr|void|half|float|double|i\d+|\d+|x', text)


class Types:
    def __init__(self, definitions):
        self.definitions = definitions
        self.cache = {}

    def parse(self, items, at):
        token = items[at]
        if token == "[":
            count = int(items[at + 1])
            element, at = self.parse(items, at + 3)
            return ("array", count, element), at + 1
        if token == "<":
            count = int(items[at + 1])
            element, at = self.parse(items, at + 3)
            return ("vector", count, element), at + 1
        if token in ("{", "<{"):
            packed = token == "<{"
            members = []
            at += 1
            while items[at] not in ("}", "}>"):
                member, at = self.parse(items, at)
                members.append(member)
                if items[at] == ",":
                    at += 1
            return ("struct", packed, tuple(members)), at + 1
        if token.startswith("%"):
            return ("named", token), at + 1
        return ("scalar", token), at + 1

    def of(self, text):
        try:
            parsed, _ = self.parse(tokens(text), 0)
        except (IndexError, ValueError) as error:
            raise Unsupported(f"type {text}") from error
        return parsed

    def resolve(self, kind):
        if kind[0] == "named":
            body = self.definitions.get(kind[1])
            if body is None or body.strip() == "opaque":
                raise Unsupported(f"opaque type {kind[1]}")
            return self.resolve(self.of(body))
        return kind

    def layout(self, kind):
        kind = self.resolve(kind)
        if kind[0] == "scalar":
            name = kind[1]
            if name in ("ptr", "i64", "double"):
                return 8, 8
            if name in ("x86_fp80", "fp128", "i128"):
                return 16, 16
            if name in ("i32", "float"):
                return 4, 4
            if name in ("i16", "half"):
                return 2, 2
            if name in ("i8", "i1"):
                return 1, 1
            if re.fullmatch(r"i\d+", name) and int(name[1:]) <= 64:
                size = (int(name[1:]) + 7) // 8
                return size, 1 << (size - 1).bit_length()
            raise Unsupported(f"type {name}")
        if kind[0] == "array":
            size, align = self.layout(kind[2])
            return size * kind[1], align
        if kind[0] == "vector":
            size, _ = self.layout(kind[2])
            total = size * kind[1]
            return total, min(max(total, 1), 16) if total & (total - 1) == 0 else 16
        offset, largest = 0, 1
        for member in kind[2]:
            size, align = self.layout(member)
            if not kind[1]:
                offset = (offset + align - 1) // align * align
                largest = max(largest, align)
            offset += size
        if not kind[1]:
            offset = (offset + largest - 1) // largest * largest
        return offset, largest

    def flatten(self, kind, base=0):
        kind = self.resolve(kind)
        if kind[0] in ("scalar", "vector"):
            yield base, kind
            return
        if kind[0] == "array":
            size, _ = self.layout(kind[2])
            for index in range(kind[1]):
                yield from self.flatten(kind[2], base + index * size)
            return
        offset = 0
        for member in kind[2]:
            size, align = self.layout(member)
            if not kind[1]:
                offset = (offset + align - 1) // align * align
            yield from self.flatten(member, base + offset)
            offset += size

    def narrowed(self, kind):
        kind = self.resolve(kind)
        if kind == ("scalar", "x86_fp80"):
            return ("scalar", "double")
        if kind[0] in ("array", "vector"):
            return (kind[0], kind[1], self.narrowed(kind[2]))
        if kind[0] == "struct":
            return ("struct", kind[1], tuple(self.narrowed(member) for member in kind[2]))
        return kind

    def floating(self, kind):
        kind = self.resolve(kind)
        return (kind[0] == "scalar" and kind[1] in ("float", "double", "half")) or kind[0] == "vector"

    def homogeneous(self, kind):
        pieces = list(self.flatten(kind))
        if not 1 <= len(pieces) <= 4 or len({piece for _, piece in pieces}) != 1 or not self.floating(pieces[0][1]):
            return None
        return pieces


def split_top(text):
    parts, depth, current = [], 0, []
    for character in text:
        if character in "([{<":
            depth += 1
        elif character in ")]}>":
            depth -= 1
        if character == "," and depth == 0:
            parts.append("".join(current).strip())
            current = []
        else:
            current.append(character)
    if "".join(current).strip():
        parts.append("".join(current).strip())
    return parts


def parameter(text):
    items = tokens(text)
    name = text.split()[-1] if text.split()[-1].startswith("%") else ""
    byval = re.search(r"byval\((%[^)]*|\{[^)]*\})\)", text)
    sret = " sret(" in f" {text}"
    align = re.search(r"\balign (\d+)", text)
    return {"text": text, "type": items, "name": name.lstrip("%").strip('"'), "byval": byval.group(1) if byval else None, "sret": sret,
            "align": int(align.group(1)) if align else 8}


def build_command(entry):
    arguments = shlex.split(entry["command"]) if "command" in entry else list(entry["arguments"])
    kept = []
    skip = False
    for argument in arguments:
        if skip:
            skip = False
            continue
        if argument in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
            continue
        if argument in ("-c", "-MD", "-MMD") or argument.startswith(("-march=", "-mcpu=", "-mtune=")):
            continue
        kept.append(argument)
    return kept


def without(arguments, options):
    kept = []
    index = 0
    while index < len(arguments):
        width = 2 if arguments[index] == "-Xclang" else 1
        if arguments[index + width - 1] in options:
            index += 2 * width
            continue
        kept += arguments[index:index + width]
        index += width
    return kept


def without_assembly(text):
    pieces, copied, start, depth, operands = [], 0, None, 0, False
    for match in ASSEMBLY_TOKEN.finditer(text):
        token = match.group()
        if start is None:
            if token in ("asm", "__asm", "__asm__"):
                start, depth, operands = match.start(), 0, False
        elif token == "(":
            depth += 1
        elif token == ")":
            depth -= 1
            if depth == 0:
                if operands:
                    pieces += [text[copied:start], "\n" * text.count("\n", start, match.end())]
                    copied = match.end()
                start = None
        elif token == ":":
            operands = True
    return "".join(pieces) + text[copied:]


def guest_macros():
    listing = subprocess.run(["clang", "-arch", "x86_64", "-dM", "-E", "-x", "c", os.devnull], capture_output=True, text=True, check=True).stdout
    changed = ["-U__ARM_NEON", "-U__ARM_NEON__"]
    for line in listing.splitlines():
        _, name, *value = line.split(None, 2)
        if "LDBL" in name or name == "__SIZEOF_LONG_DOUBLE__":
            changed += [f"-U{name}", f"-D{name}={''.join(value)}"]
    return changed


def compiled(command, entry, text=None):
    for _ in range(2):
        result = subprocess.run(command, cwd=entry["directory"], input=text, capture_output=True, text=True)
        if result.returncode == 0:
            return result.stdout
    raise NotLowered(next((line for line in result.stderr.splitlines() if "error:" in line), result.stderr.strip()[-300:]))


IR = ["-S", "-emit-llvm", "-O0", "-w", "-fno-discard-value-names", "-o", "-"]


def host_lowering(entry):
    return definitions_of(compiled(build_command(entry) + IR, entry))


def guest_lowering(entry, macros):
    if entry.get("portable"):
        command = build_command(entry)
        command[command.index("-arch") + 1] = "x86_64"
        return definitions_of(compiled(command + IR, entry))
    command = without(build_command(entry), ("-include-pch",))
    source = next(argument for argument in reversed(command) if Path(entry["directory"], argument).resolve() == Path(entry["directory"], entry["file"]).resolve())
    compiler = next(index for index, argument in enumerate(command) if argument.startswith("-"))
    language = command[command.index("-x") + 1] if "-x" in command else "c" if source.endswith(".c") else "c++"
    text = compiled(command[:compiler] + ["-I", str(GUEST_TYPES)] + command[compiler:] + macros + ["-E", "-w"], entry)
    command = without([argument for argument in command if argument != source], ("-x", "-include"))
    command[command.index("-arch") + 1] = "x86_64"
    return definitions_of(compiled(command + ["-x", CPP_OUTPUT[language], "-"] + IR, entry, without_assembly(text)))


def definitions_of(text):
    definitions, functions = {}, {}
    for line in text.splitlines():
        typed = TYPE_DEFINITION.match(line)
        if typed:
            definitions[typed.group("name")] = typed.group("body")
            continue
        match = DEFINE.match(line)
        if not match or LOCAL & set(match.group("attributes").split()):
            continue
        result_text = RESULT.search(match.group("attributes")).group(1)
        parts = split_top(match.group("parameters"))
        functions[match.group("name")] = {"result": result_text, "variadic": "..." in parts, "parameters": [parameter(part) for part in parts if part != "..."]}
    return Types(definitions), functions


def x86_groups(types, function):
    groups, sret = [], False
    for item in function["parameters"]:
        if item["sret"]:
            stored = re.search(r"sret\(([^)]*)\)", item["text"])
            if stored and any(piece in EXTENDED for _, piece in types.flatten(types.of(stored.group(1)))):
                raise Unsupported("80-bit long double in a hidden result")
            sret = True
            continue
        coerced = COERCED.match(item["name"])
        if coerced and coerced.group("index") == "1":
            if not groups or groups[-1]["kind"] != "registers":
                raise Unsupported("an eightbyte without its first")
            groups[-1]["pieces"].append((8, types.of(" ".join(item["type"]))))
            continue
        if item["byval"]:
            stored = types.of(item["byval"])
            pieces = list(types.flatten(stored))
            if any(piece == ("scalar", "fp128") for _, piece in pieces):
                raise Unsupported("128-bit floating-point argument")
            size, align = types.layout(stored)
            group = {"kind": "memory", "size": size, "align": max(align, item["align"], 8), "convert": None}
            if any(piece in EXTENDED for _, piece in pieces):
                narrowed = types.narrowed(stored)
                group["convert"] = pieces
                group["host_pieces"] = [(offset, types.layout(piece)[0], piece) for offset, piece in types.flatten(narrowed)]
                group["host_size"] = types.layout(narrowed)[0]
            groups.append(group)
            continue
        kind = types.of(" ".join(item["type"]))
        if kind == ("scalar", "fp128"):
            raise Unsupported("128-bit floating-point argument")
        if kind == ("scalar", "x86_fp80"):
            groups.append({"kind": "memory", "size": 16, "align": 16, "convert": [(0, kind)], "host_pieces": [(0, 8, ("scalar", "double"))], "host_size": 8})
            continue
        if kind == ("scalar", "i128"):
            groups.append({"kind": "registers", "pieces": [(0, ("scalar", "i64")), (8, ("scalar", "i64"))], "aggregate": False})
            continue
        groups.append({"kind": "registers", "pieces": [(0, kind)], "aggregate": bool(coerced)})
    return groups, sret


def place_x86(types, groups):
    gpr, xmm, stack = 0, 0, 0
    for group in groups:
        if group["kind"] == "memory":
            stack = (stack + group["align"] - 1) // group["align"] * group["align"]
            group["at"] = ("stack", stack)
            stack += (group["size"] + 7) // 8 * 8
            continue
        needs_gpr = sum(1 for _, kind in group["pieces"] if not types.floating(kind))
        needs_xmm = len(group["pieces"]) - needs_gpr
        if gpr + needs_gpr <= 6 and xmm + needs_xmm <= 8:
            locations = []
            for offset, kind in group["pieces"]:
                size, _ = types.layout(kind)
                if types.floating(kind):
                    locations.append((offset, size, ("xmm", xmm)))
                    xmm += 1
                else:
                    locations.append((offset, size, ("gpr", ARGUMENT_GPRS[gpr])))
                    gpr += 1
            group["at"] = ("registers", locations)
        elif len(group["pieces"]) == 1:
            size, _ = types.layout(group["pieces"][0][1])
            group["at"] = ("registers", [(0, size, ("stack", stack))])
            stack += 8
            if types.floating(group["pieces"][0][1]):
                xmm = 8
        else:
            raise Unsupported("a split aggregate without registers left")
        group["size"] = max(offset + size for offset, size, _ in group["at"][1]) if group["at"][0] == "registers" else group["size"]
    return stack


def arm64_groups(types, function, x86):
    groups, sret = [], False
    parameters = [item for item in function["parameters"] if not item["sret"]]
    sret = len(parameters) != len(function["parameters"])
    if len(parameters) != len(x86):
        raise Unsupported(f"{len(x86)} x86-64 arguments and {len(parameters)} arm64 arguments")
    for item, guest in zip(parameters, x86):
        kind = types.of(" ".join(item["type"]))
        if guest["kind"] == "memory" and kind == ("scalar", "ptr"):
            if guest.get("convert"):
                if len(guest["convert"]) > 4 or any(piece not in EXTENDED for _, piece in guest["convert"]):
                    raise Unsupported("an 80-bit long double aggregate that arm64 passes as a pointer to a copy")
                guest["raw"] = True
            groups.append({"kind": "indirect"})
            continue
        if guest.get("convert") and len(guest["convert"]) == 1 and guest["size"] == 16 and kind == ("scalar", "i128"):
            guest["raw"] = True
            groups.append({"kind": "general", "size": 16, "align": 16, "aggregate": True})
            continue
        if guest.get("convert") and types.layout(kind)[0] != guest["host_size"]:
            raise Unsupported("an 80-bit long double argument whose arm64 size differs from its members as doubles")
        homogeneous = types.homogeneous(kind) if kind[0] in ("array", "struct", "named") else None
        if homogeneous:
            groups.append({"kind": "vector", "pieces": homogeneous, "aggregate": True})
            continue
        size, align = types.layout(kind)
        if kind[0] in ("array", "struct", "named") or kind == ("scalar", "i128"):
            if size > 16:
                raise Unsupported(f"arm64 argument of {size} bytes in registers")
            groups.append({"kind": "general", "size": size, "align": align, "aggregate": True})
            continue
        groups.append({"kind": "vector" if types.floating(kind) else "general", "pieces": [(0, kind)], "size": size, "align": align, "aggregate": False})
    return groups, sret


def place_arm64(types, groups):
    ngrn, nsrn, stack = 0, 0, 0
    for group in groups:
        if group["kind"] == "indirect":
            if ngrn < 8:
                group["at"] = [(0, 8, ("x", ngrn))]
                ngrn += 1
            else:
                group["at"] = [(0, 8, ("stack", stack))]
                stack += 8
            continue
        if group["kind"] == "vector":
            pieces = group["pieces"]
            if nsrn + len(pieces) <= 8:
                group["at"] = []
                for offset, kind in pieces:
                    size, _ = types.layout(kind)
                    group["at"].append((offset, size, ("v", nsrn)))
                    nsrn += 1
                continue
            if len(pieces) > 1:
                raise Unsupported("a floating-point aggregate on the arm64 stack")
            nsrn = 8
            size, _ = types.layout(pieces[0][1])
            stack = (stack + size - 1) // size * size
            group["at"] = [(0, size, ("stack", stack))]
            stack += size
            continue
        size, align = group["size"], group["align"]
        registers = (size + 7) // 8
        if align == 16 and registers == 2:
            ngrn = (ngrn + 1) // 2 * 2
        if ngrn + registers <= 8:
            group["at"] = [(8 * index, min(8, size - 8 * index), ("x", ngrn + index)) for index in range(registers)]
            ngrn += registers
            continue
        ngrn = 8
        natural = max(align, 8) if group["aggregate"] else align
        stack = (stack + natural - 1) // natural * natural
        group["at"] = [(0, size, ("stack", stack))]
        stack += (size + 7) // 8 * 8 if group["aggregate"] else size
    return stack


def x86_result(types, function, sret):
    text = function["result"]
    if sret:
        return ("memory", None)
    if text == "void":
        return ("none", None)
    kind = types.of(text)
    pieces = list(types.flatten(kind))
    if any(piece == ("scalar", "fp128") for _, piece in pieces):
        raise Unsupported("128-bit floating-point result")
    if any(piece in EXTENDED for _, piece in pieces):
        if len(pieces) > 2 or any(piece not in EXTENDED for _, piece in pieces):
            raise Unsupported("an x86-64 result mixing 80-bit long double with other members")
        return ("x87", [(offset, 8, ("x87", index)) for index, (offset, _) in enumerate(pieces)])
    members = list(kind[2]) if kind[0] == "struct" else [("scalar", "i64")] * 2 if kind == ("scalar", "i128") else [kind]
    if len(members) > 2:
        raise Unsupported(f"x86-64 result {text}")
    locations, gpr, xmm = [], 0, 0
    for index, member in enumerate(members):
        size, _ = types.layout(member)
        if types.floating(member):
            locations.append((8 * index, size, ("xmm", xmm)))
            xmm += 1
        else:
            locations.append((8 * index, size, ("gpr", ("rax", "rdx")[gpr])))
            gpr += 1
    return ("registers", locations)


def arm64_result(types, function, sret):
    text = function["result"]
    if sret:
        return ("memory", None)
    if text == "void":
        return ("none", None)
    kind = types.of(text)
    homogeneous = types.homogeneous(kind) if kind[0] in ("array", "struct", "named") else None
    if homogeneous:
        return ("registers", [(offset, types.layout(piece)[0], ("v", index)) for index, (offset, piece) in enumerate(homogeneous)])
    size, _ = types.layout(kind)
    if size > 16:
        raise Unsupported(f"arm64 result of {size} bytes in registers")
    if types.floating(kind):
        return ("registers", [(0, size, ("v", 0))])
    return ("registers", [(8 * index, min(8, size - 8 * index), ("x", index)) for index in range((size + 7) // 8)])


def plan(types_x86, guest, types_arm64, host):
    x86, x86_sret = x86_groups(types_x86, guest)
    arm64, arm64_sret = arm64_groups(types_arm64, host, x86)
    x86_result_place = x86_result(types_x86, guest, x86_sret)
    arm64_result_place = arm64_result(types_arm64, host, arm64_sret)
    if (guest.get("variadic") or host.get("variadic")) and any(group.get("aggregate") or group["kind"] in ("memory", "indirect") for group in x86 + arm64):
        raise Unsupported("a variadic export with aggregate arguments")
    aggregate = any(group.get("aggregate") or group["kind"] in ("memory", "indirect") for group in x86 + arm64)
    if x86_sret and not arm64_sret and arm64_result_place[0] == "none":
        raise Unsupported("hidden result on x86-64 only, with no arm64 result")
    if arm64_sret and not x86_sret and x86_result_place[0] != "x87":
        raise Unsupported("hidden result on arm64 only")
    result_differs = x86_result_place != ("memory", None) and arm64_result_place != ("memory", None) and \
        [(o, s, l[0]) for o, s, l in x86_result_place[1] or []] != [(o, s, {"x": "gpr", "v": "xmm"}[l[0]]) for o, s, l in arm64_result_place[1] or []]
    if x86_sret:
        x86 = [{"kind": "registers", "pieces": [(0, ("scalar", "ptr"))], "result": True}] + x86
    x86_stack = place_x86(types_x86, x86)
    if x86_sret:
        x86 = x86[1:]
    arm64_stack = place_arm64(types_arm64, arm64)
    if not aggregate and not result_differs and not x86_sret and not arm64_sret and arm64_stack == 0:
        return None
    return {"x86": x86, "arm64": arm64, "x86_sret": x86_sret, "arm64_sret": arm64_sret, "x86_result": x86_result_place,
            "arm64_result": arm64_result_place, "stack": (arm64_stack + 15) // 16 * 16, "x86_stack": x86_stack}


def bridged(guest_pieces, host_pieces, result=False):
    names = {("gpr", name): ("x", index) for index, name in enumerate(("rax", "rdx") if result else ARGUMENT_GPRS)}
    names.update({("xmm", index): ("v", index) for index in range(8)})
    for offset, size, location in host_pieces:
        covering = [piece for piece in guest_pieces if piece[0] <= offset < piece[0] + max(piece[1], 8 if piece[2][0] == "gpr" else piece[1])]
        if len(covering) != 1 or covering[0][0] != offset or names.get(tuple(covering[0][2])) != tuple(location):
            return False
        if location[0] == "v" and covering[0][1] != size:
            return False
    return len(guest_pieces) == len(host_pieces)


def fixed_registers(types, function):
    gp, fp = 0, 0
    for item in function["parameters"]:
        if item["sret"] or item["byval"]:
            raise Unsupported("a variadic export with a hidden result or an aggregate argument")
        kind = types.resolve(types.of(" ".join(item["type"])))
        if kind[0] != "scalar" and kind[0] != "vector":
            raise Unsupported("a variadic export with an aggregate argument")
        if kind in EXTENDED:
            raise Unsupported("a variadic export with a named 80-bit long double")
        if types.floating(kind):
            fp += 1
        else:
            gp += 1
    if gp > len(ARGUMENT_GPRS) or fp > 8:
        raise Unsupported("a variadic export with named arguments on the stack")
    return gp, fp


def needs_plan(entry):
    if entry["x86_sret"] or entry["arm64_sret"]:
        return True
    for guest, host in zip(entry["x86"], entry["arm64"]):
        if guest["kind"] != "registers" or host["kind"] == "indirect" or not bridged(guest["at"][1], host["at"]):
            return True
    if entry["x86_result"][0] == "none":
        return False
    if entry["x86_result"][0] == "registers" and entry["arm64_result"][0] == "registers":
        return not bridged(entry["x86_result"][1], entry["arm64_result"][1], True)
    return entry["x86_result"][0] != entry["arm64_result"][0]


def source_location(location):
    kind, index = location
    if kind == "gpr":
        return f"s + {GPR_OFFSETS[index]}"
    if kind == "xmm":
        return f"s + {XMM_OFFSET + XMM_STRIDE * index}"
    return f"a + {index}"


def destination(location):
    kind, index = location
    if kind == "x":
        return f"(unsigned char*)&f->x[{index}]"
    if kind == "v":
        return f"f->v[{index}]"
    return f"f->stack + {index}"


def emit(out, key, entry):
    lines = [f"static void m{key}(const unsigned char* s, struct Aps5HostFrame* f) {{",
             "    const unsigned char* a = (const unsigned char*)(*(const unsigned long long*)(s + 32) + 8);",
             "    unsigned char* t = f->scratch;"]
    scratch = 0
    if entry["x86_sret"]:
        lines.append(f"    memcpy(&f->guestResult, s + {GPR_OFFSETS['rdi']}, 8);")
        if entry["arm64_sret"]:
            lines.append("    f->x[8] = f->guestResult;")
    elif entry["arm64_sret"] and entry["x86_result"][0] != "x87":
        raise Unsupported("hidden result on arm64 only")
    for guest, host in zip(entry["x86"], entry["arm64"]):
        if guest.get("raw"):
            base = scratch
            scratch += 16 * len(guest["convert"])
            lines.append(f"    memset(t + {base}, 0, {16 * len(guest['convert'])});")
            for offset, _ in guest["convert"]:
                lines.append(f"    memcpy(t + {base + offset}, a + {guest['at'][1] + offset}, 10);")
            if host["kind"] == "indirect":
                lines.append(f"    {{ unsigned long long p = (unsigned long long)(t + {base}); memcpy({destination(host['at'][0][2])}, &p, 8); }}")
            else:
                for offset, size, location in host["at"]:
                    lines.append(f"    memcpy({destination(location)}, t + {base + offset}, {size});")
            continue
        if guest["kind"] == "memory" and host["kind"] == "indirect":
            lines.append(f"    {{ unsigned long long p = (unsigned long long)(a + {guest['at'][1]}); memcpy({destination(host['at'][0][2])}, &p, 8); }}")
            continue
        if host["kind"] == "indirect":
            raise Unsupported("an arm64 copy of an aggregate passed in x86-64 registers")
        base = scratch
        scratch += (max(guest.get("size", 16), 16) + 15) // 16 * 16
        if guest["kind"] == "memory" and guest.get("convert"):
            converted = scratch
            scratch += (max(guest["size"], 16) + 15) // 16 * 16
            lines.append(f"    memcpy(t + {converted}, a + {guest['at'][1]}, {guest['size']});")
            for (guest_offset, piece), (host_offset, size, _) in zip(guest["convert"], guest["host_pieces"]):
                if piece == ("scalar", "x86_fp80"):
                    lines.append(f"    {{ double d = aps5_x87_load80(t + {converted + guest_offset}); memcpy(t + {base + host_offset}, &d, 8); }}")
                else:
                    lines.append(f"    memcpy(t + {base + host_offset}, t + {converted + guest_offset}, {size});")
        elif guest["kind"] == "memory":
            lines.append(f"    memcpy(t + {base}, a + {guest['at'][1]}, {guest['size']});")
        else:
            for offset, size, location in guest["at"][1]:
                lines.append(f"    memcpy(t + {base + offset}, {source_location(location)}, {size if location[0] == 'stack' else (8 if location[0] == 'gpr' else size)});")
        for offset, size, location in host["at"]:
            width = 8 if location[0] == "x" and not host.get("aggregate") else size
            lines.append(f"    memcpy({destination(location)}, t + {base + offset}, {width});")
    returned = None
    if entry["arm64_sret"] and not entry["x86_sret"]:
        returned = scratch
        scratch += 16 * len(entry["x86_result"][1])
        lines.append(f"    f->x[8] = (unsigned long long)(f->scratch + {returned});")
    if scratch > 1024:
        raise Unsupported("more than 1024 bytes of aggregate arguments")
    if entry["stack"] > 512:
        raise Unsupported("more than 512 bytes of arm64 stack arguments")
    lines.append(f"    f->stackBytes = {entry['stack']};")
    lines.append("}")
    body = "\n".join(lines[3:])
    lines = lines[:1] + [line for line, name in ((lines[1], "a + "), (lines[2], "t + ")) if name in body] + lines[3:]
    lines.append(f"static void r{key}(unsigned char* s, const struct Aps5HostFrame* f) {{")
    host_kind, host_places = entry["arm64_result"]
    guest_kind, guest_places = entry["x86_result"]
    if guest_kind == "memory" and host_kind != "memory":
        lines.append("    unsigned char* m = (unsigned char*)f->guestResult;")
        for offset, size, location in host_places:
            source = f"&f->x[{location[1]}]" if location[0] == "x" else f"f->v[{location[1]}]"
            lines.append(f"    memcpy(m + {offset}, {source}, {size});")
        lines.append("    memcpy(s, &f->guestResult, 8);")
    elif guest_kind == "memory":
        lines.append("    memcpy(s, &f->guestResult, 8);")
    elif guest_kind == "x87":
        if returned is not None:
            sources = [f"aps5_x87_load80(f->scratch + {returned + 16 * index})" for index in range(len(guest_places))]
        elif host_kind == "registers" and len(guest_places) == 1 and [location for _, _, location in host_places] == [("x", 0), ("x", 1)]:
            sources = ["aps5_x87_load80((const unsigned char*)&f->x[0])"]
        elif host_kind == "registers" and len(host_places) == len(guest_places) and all(location[0] == "v" and size == 8 for _, size, location in host_places):
            sources = [f"aps5_x87_double(f->v[{location[1]}])" for _, _, location in host_places]
        else:
            raise Unsupported("an 80-bit long double result that arm64 returns neither as doubles nor as 80 bits")
        lines.append(f"    unsigned top = 0;")
        lines.append(f"    memcpy(&top, s + {X87_TOP_OFFSET}, 4);")
        for source in reversed(sources):
            lines.append("    top = (top - 1) & 7;")
            lines.append(f"    {{ double d = {source}; memcpy(s + {ST_OFFSET} + 8 * top, &d, 8); }}")
        lines.append(f"    memcpy(s + {X87_TOP_OFFSET}, &top, 4);")
    elif guest_kind == "registers":
        lines.append("    unsigned char t[32] = {0};")
        for offset, size, location in host_places:
            source = f"&f->x[{location[1]}]" if location[0] == "x" else f"f->v[{location[1]}]"
            lines.append(f"    memcpy(t + {offset}, {source}, {size});")
        for offset, size, location in guest_places:
            if location[0] == "gpr":
                lines.append(f"    memcpy(s + {GPR_OFFSETS[location[1]]}, t + {offset}, 8);")
            else:
                lines.append(f"    memset(s + {XMM_OFFSET + XMM_STRIDE * location[1]}, 0, 16);")
                lines.append(f"    memcpy(s + {XMM_OFFSET + XMM_STRIDE * location[1]}, t + {offset}, {size});")
    lines.append("}")
    out.extend(lines)


def compare(entry, macros):
    side = "arm64"
    try:
        host = host_lowering(entry)
        if not any(export_name(name) for name in host[1]):
            return entry["file"], host, host, None
        side = "x86-64"
        return entry["file"], host, guest_lowering(entry, macros), None
    except NotLowered as error:
        return entry["file"], None, None, f"{side}: {error}"


def commands(build, names):
    database = build / "compile_commands.json"
    if not database.exists():
        listing = subprocess.run(["ninja", "-C", str(build), "-t", "compdb"], capture_output=True, text=True, check=True).stdout
        database.write_text(listing)
    source = Path(next(line.split("=", 1)[1] for line in (build / "CMakeCache.txt").read_text().splitlines() if line.startswith("CMAKE_HOME_DIRECTORY:")))
    roots = [str(source / "core/libs/prx" / name) + os.sep for name in names] if names else [str(source / "core/libs/prx") + os.sep]
    chosen = {}
    for entry in json.loads(database.read_text()):
        file = str(Path(entry["directory"], entry["file"]).resolve())
        if file.startswith(tuple(roots)) and "/tests/" not in file and file.endswith((".c", ".cc", ".cpp")):
            test_target = "test" in Path(entry.get("output", "")).parent.as_posix()
            if file not in chosen or (chosen[file][0] and not test_target):
                chosen[file] = (test_target, entry)
    for _, entry in chosen.values():
        yield entry


def source_commands(files):
    for file in files:
        path = Path(file).resolve()
        yield {"portable": True, "directory": str(path.parent), "file": str(path), "arguments": ["clang", "-arch", "arm64", "-x", "c", "-c", str(path)]}


def export_name(name):
    if "_nid_no_patch" in name:
        return None
    return name[: -len("_nid_postfix")] if name.endswith("_nid_postfix") else name


HEADER = """#include <string.h>

struct Aps5HostFrame {
    unsigned long long x[9];
    unsigned long long padding;
    unsigned char v[8][16];
    unsigned long long stackBytes;
    unsigned long long guestResult;
    unsigned char stack[512];
    unsigned char scratch[1024];
};

double aps5_x87_load80(const unsigned char* memory);

static inline double aps5_x87_double(const unsigned char* memory) {
    double value;
    memcpy(&value, memory, 8);
    return value;
}

struct Aps5AbiExport {
    const char* nid;
    void (*marshal)(const unsigned char* state, struct Aps5HostFrame* frame);
    void (*result)(unsigned char* state, const struct Aps5HostFrame* frame);
};

struct Aps5VariadicExport {
    const char* nid;
    unsigned fixedGp;
    unsigned fixedFp;
};
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--libraries", nargs="*", default=[])
    parser.add_argument("--sources", nargs="*", default=[])
    parser.add_argument("--jobs", type=int, default=os.cpu_count(), help="sources compiled at once")
    arguments = parser.parse_args()
    entries = list(source_commands(arguments.sources)) if arguments.sources else list(commands(arguments.build.resolve(), arguments.libraries))
    hidden, plans, variadic, problems, unbuilt = {}, {}, {}, [], []
    with concurrent.futures.ThreadPoolExecutor(arguments.jobs) as pool:
        for file, arm64, x86, failure in pool.map(compare, entries, itertools.repeat(guest_macros())):
            if failure is not None:
                unbuilt.append(f"{file}: {failure}")
                continue
            types_arm64, host_functions = arm64
            types_x86, guest_functions = x86
            for name, host in host_functions.items():
                exported = export_name(name)
                guest = guest_functions.get(name)
                if exported is None or nid(exported) in plans or nid(exported) in variadic:
                    continue
                if guest is None:
                    problems.append(f"{exported}: no x86-64 definition of this name ({file})")
                    continue
                try:
                    if guest["variadic"] or host["variadic"]:
                        if not (guest["variadic"] and host["variadic"]):
                            raise Unsupported("variadic on one architecture only")
                        variadic[nid(exported)] = fixed_registers(types_x86, guest)
                        continue
                    entry = plan(types_x86, guest, types_arm64, host)
                    if entry is None or not needs_plan(entry):
                        continue
                    simple_hidden = entry["x86_sret"] and entry["arm64_sret"] and not any(
                        group.get("aggregate") or group["kind"] in ("memory", "indirect") for group in entry["x86"] + entry["arm64"]) and entry["stack"] == 0
                    if simple_hidden:
                        hidden[nid(exported)] = exported
                        continue
                    lines = []
                    emit(lines, len(plans), entry)
                    plans[nid(exported)] = (exported, lines, len(plans))
                except Unsupported as error:
                    problems.append(f"{exported}: {error} ({file})")
    if arguments.report:
        arguments.report.write_text("".join(f"{line}\n" for line in sorted(problems) + sorted(unbuilt)))
    if unbuilt:
        arguments.output.unlink(missing_ok=True)
        print("\n".join(sorted(unbuilt)), file=sys.stderr)
        sys.exit(f"{arguments.output} not written: {len(unbuilt)} of {len(entries)} sources do not compile")
    with arguments.output.open("w") as out:
        out.write(HEADER)
        out.write("\nconst char* const aps5_hidden_result_exports[] = {\n")
        for key in sorted(hidden):
            out.write(f'    "{key}",\n')
        out.write("    0,\n};\n\n")
        for key in sorted(plans):
            out.write("\n".join(plans[key][1]) + "\n")
        out.write("\nconst struct Aps5AbiExport aps5_abi_exports[] = {\n")
        for key in sorted(plans):
            index = plans[key][2]
            out.write(f'    {{"{key}", m{index}, r{index}}},\n')
        out.write("    {0, 0, 0},\n};\n")
        out.write("\nconst struct Aps5VariadicExport aps5_variadic_exports[] = {\n")
        for key in sorted(variadic):
            out.write(f'    {{"{key}", {variadic[key][0]}, {variadic[key][1]}}},\n')
        out.write("    {0, 0, 0},\n};\n")
    print(f"{len(hidden)} hidden-result exports, {len(plans)} plans and {len(variadic)} variadic exports written to {arguments.output}; {len(problems)} exports not translated")


if __name__ == "__main__":
    main()
