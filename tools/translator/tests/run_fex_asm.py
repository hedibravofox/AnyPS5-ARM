"""Runs FEX's x86 instruction tests (FEX-Emu/FEX unittests/ASM, MIT) through the native arm64 translator.

usage: run_fex_asm.py <build-translator> <work directory> [--asm DIR] [--suite subset|all] [--filter SUBSTRING] [--jobs N] [--known FILE]

The tests come from the 3rdparty/FEX submodule (git submodule update --init 3rdparty/FEX; its own
submodules are not needed). The subset suite covers the integer, flags, SSE and X87_F64 folders.

Each test is assembled with nasm at 0x10000, wrapped in an ELF, translated, linked with fex_asm_host.cpp
and run until its hlt; the registers it lists are compared with the test's expectations. macOS arm64
cannot map below 4 GiB, so every literal inside a data region the test uses is moved up by Shift.

The subset's known failures are the tests named under "FEX instruction tests that fail" in
docs/dev/TechnicalDebt.md with the pending fragments of docs/dev/debt/changes applied. The run ends with "FEX asm: <passed>/<run>" and fails when a subset test
outside that list fails or one inside it passes."""
import argparse, collections, concurrent.futures, json, pathlib, re, shutil, struct, subprocess, sys

HERE = pathlib.Path(__file__).resolve().parent
FEX_ASM = HERE.parents[2] / "3rdparty/FEX/unittests/ASM"
Categories = {
    "integer": [".", "Primary", "PrimaryGroup", "TwoByte", "Secondary", "SecondaryModRM", "OpSize", "REP", "REPNE", "Atomics"],
    "flags": ["Flags", "ConstProp"],
    "sse": ["H0F38", "H0F3A", "SSELanePreservation", "SSE4a"],
    "x87_f64": ["X87_F64"],
    "avx": ["VEX"],
    "x87": ["X87"],
    "regressions": ["FEX_bugs", "Multiblock", "GameTests"],
    "out_of_scope": ["SelfModifyingCode", "modrm_oob", "3DNow", "MMX", "cmpccxadd"],
}
Subset = ["integer", "flags", "sse", "x87_f64"]
MissingOnPs5 = {"3DNOW", "AVX_VNNI", "CMPCCXADD", "SERIALIZE", "AVX_NE_CONVERT", "AVX_VNNI_INT8", "AVX_VNNI_INT16", "AVX_IFMA", "SHA512", "EMMI", "LINUX"}
RUNTIME = HERE.parent / "runtime"
DEBT_FOLD = HERE.parents[2] / "tools/debt_fold.py"
KnownHeading = "FEX instruction tests that fail"
LLVM = "/opt/homebrew/opt/llvm/bin"
Shift = 0x70_0000_0000
CodeBase = 0x10000
PageSize = 0x4000
DefaultRegions = [(0xE000_0000, PageSize * 10), (0xE800_0000 - PageSize, PageSize * 2)]
Gprs = ["RAX", "RCX", "RDX", "RBX", "RSP", "RBP", "RSI", "RDI", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"]
Wide = {"eax": "rax", "ebx": "rbx", "ecx": "rcx", "edx": "rdx", "esi": "rsi", "edi": "rdi", "esp": "rsp", "ebp": "rbp", **{f"r{i}d": f"r{i}" for i in range(8, 16)}}
Literal = re.compile(r"\b0x[0-9a-fA-F_]+\b")


def number(text):
    if isinstance(text, list):
        text = text[0]
    return int(str(text).replace("_", ""), 0)


def merged(regions):
    pages = sorted(((start & ~(PageSize - 1)) + Shift, ((start + size + PageSize - 1) & ~(PageSize - 1)) + Shift) for start, size in regions)
    out = []
    for begin, end in pages:
        if out and begin <= out[-1][1]:
            out[-1][1] = max(out[-1][1], end)
        else:
            out.append([begin, end])
    return out


def instruction_at(binary, offset):
    hexes = " ".join(f"0x{byte:02x}" for byte in binary[offset:offset + 15])
    shown = subprocess.run([f"{LLVM}/llvm-mc", "--disassemble", "-triple=x86_64", "--output-asm-variant=1"], input=hexes, capture_output=True, text=True)
    lines = [line.strip() for line in shown.stdout.splitlines() if line.strip() and not line.strip().startswith(".")]
    return lines[0] if lines else "?"


def config_of(source):
    parts = source.split("%ifdef CONFIG", 1)
    if len(parts) < 2 or "%endif" not in parts[1]:
        return {}, source
    text, rest = parts[1].split("%endif", 1)
    return json.loads(text), rest


def regions_of(config):
    regions = list(DefaultRegions)
    for address, size in config.get("MemoryRegions", {}).items():
        regions.append((number(address), number(size)))
    return regions


def inside(value, regions):
    return any(start <= value < start + size for start, size in regions)


def near(value, regions):
    return any(start - PageSize <= value < start + size + PageSize for start, size in regions)


def relocate(code, regions):
    lines = []
    for line in code.splitlines():
        body, semicolon, comment = line.partition(";")
        moved = False

        def shift(match):
            nonlocal moved
            value = number(match.group(0))
            if not inside(value, regions):
                return match.group(0)
            moved = True
            return hex(value + Shift)

        body = Literal.sub(shift, body)
        if moved:
            found = re.match(r"(\s*mov\s+)(\w+)(\s*,)", body, re.IGNORECASE)
            if found and found.group(2).lower() in Wide:
                body = found.group(1) + Wide[found.group(2).lower()] + body[found.end(2):]
        lines.append(body + semicolon + comment)
    return "\n".join(lines)


def elf_of(binary):
    header_size, offset = 64 + 56, 0x1000
    header = b"\x7fELF" + bytes([2, 1, 1, 9]) + bytes(8)
    header += struct.pack("<HHIQQQIHHHHHH", 2, 62, 1, CodeBase, 64, 0, 0, 64, 56, 1, 64, 0, 0)
    segment = struct.pack("<IIQQQQQQ", 1, 7, offset, CodeBase, CodeBase, len(binary), len(binary) + 0x1000, 0x1000)
    image = header + segment
    return image + bytes(offset - len(image)) + binary


def build_host(build, work):
    objects = work / "host"
    objects.mkdir(parents=True, exist_ok=True)
    renames = ["-Dmain=aps5_runtime_main", "-Daps5_trap=aps5_runtime_trap", "-Daps5_unsupported=aps5_runtime_unsupported"]
    steps = [
        ["clang++", "-arch", "arm64", "-std=c++20", "-O2", "-c", *renames, str(RUNTIME / "Runtime.cpp"), "-o", str(objects / "runtime.o")],
        ["clang", "-arch", "arm64", "-c", str(RUNTIME / "HostBridge.S"), "-o", str(objects / "bridge.o")],
        ["clang++", "-arch", "arm64", "-std=c++20", "-O2", "-c", str(HERE / "fex_asm_host.cpp"), "-o", str(objects / "host.o")],
    ]
    for step in steps:
        subprocess.run(step, check=True)
    return [objects / "runtime.o", objects / "bridge.o", objects / "host.o"]


def x87_bits(double_bits):
    value = struct.unpack("<d", struct.pack("<Q", double_bits))[0]
    sign = 0x8000 if double_bits >> 63 else 0
    if value != value:
        return 0xC000000000000000, sign | 0x7FFF
    if value in (float("inf"), float("-inf")):
        return 0x8000000000000000, sign | 0x7FFF
    if value == 0:
        return 0, sign
    exponent = (double_bits >> 52) & 0x7FF
    fraction = double_bits & ((1 << 52) - 1)
    if exponent == 0:
        shift = fraction.bit_length()
        return fraction << (64 - shift), sign | (shift - 1 - 1074 + 16383)
    return ((1 << 63) | (fraction << 11)), sign | (exponent - 1023 + 16383)


def compare(config, state, regions):
    problems = []
    for name, expected in config.get("RegData", {}).items():
        key = name.upper()
        if key in Gprs:
            actual = int(state["gpr"][Gprs.index(key)], 16)
            want = number(expected)
            if actual != want and not (near(want, regions) and actual == want + Shift):
                problems.append(f"{key}={actual:#x} want {want:#x}")
        elif key.startswith("XMM"):
            lanes = [int(lane, 16) for lane in state["ymm"][int(key[3:])]]
            wants = [number(value) for value in expected]
            if lanes[:len(wants)] != wants:
                problems.append(f"{key}={[hex(lane) for lane in lanes[:len(wants)]]} want {[hex(w) for w in wants]}")
        elif key.startswith("MM"):
            physical = int(key[2:])
            bits = int(state["st"][physical], 16)
            mantissa, exponent = (bits, 0xFFFF) if state["mmx"][physical] else x87_bits(bits)
            wants = [number(value) for value in (expected if isinstance(expected, list) else [expected])]
            got = [mantissa, exponent][:len(wants)]
            if got != wants:
                problems.append(f"{key}={[hex(g) for g in got]} want {[hex(w) for w in wants]}")
        else:
            problems.append(f"harness: unknown register {name}")
    return problems


def run_one(path, root, build, work, host):
    name = str(path.relative_to(root))
    folder = work / "cases" / name.replace("/", "__")
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    source = path.read_text(errors="replace")
    try:
        config, code = config_of(source)
    except json.JSONDecodeError as error:
        return name, "harness", f"config: {error}", []
    if config.get("Mode", "64BIT").upper() == "32BIT":
        return name, "skip-32bit", "", []
    needed = {feature.upper() for feature in config.get("HostFeatures", [])} & MissingOnPs5
    if needed:
        return name, "skip-not-on-ps5", ",".join(sorted(needed)), []
    regions = regions_of(config)
    (folder / "test.asm").write_text("BITS 64\nORG 0x10000\n" + relocate(code, regions) + "\nret\n")
    assembled = subprocess.run(["nasm", "-i", str(root / "Includes") + "/", "-i", str(path.parent) + "/", str(folder / "test.asm"), "-o", str(folder / "test.bin")],
                               capture_output=True, text=True)
    if assembled.returncode != 0:
        return name, "assemble", assembled.stderr.strip()[-300:], []
    (folder / "eboot.elf").write_bytes(elf_of((folder / "test.bin").read_bytes()))
    translated = subprocess.run([str(build / "aps5-translator"), str(folder / "eboot.elf"), str(folder / "guest.o")], capture_output=True, text=True, timeout=900)
    unsupported = re.findall(r"unsupported: (.+) \(\d+\)", translated.stderr)
    if translated.returncode != 0:
        return name, "translate", translated.stderr.strip()[-300:], unsupported
    linked = subprocess.run(["clang++", "-arch", "arm64", str(folder / "guest.o"), *map(str, host), "-o", str(folder / "test")], capture_output=True, text=True)
    if linked.returncode != 0:
        return name, "link", linked.stderr.strip()[-300:], unsupported
    with open(folder / "regions.txt", "w") as spec:
        for begin, end in merged(regions):
            spec.write(f"region {begin:x} {end - begin:x}\n")
        for address, data in config.get("MemoryData", {}).items():
            spec.write(f"data {number(address) + Shift:x} {str(data).replace('0x', '').replace(' ', '')}\n")
    try:
        executed = subprocess.run([str(folder / "test"), str(folder / "regions.txt")], capture_output=True, text=True, timeout=20)
    except subprocess.TimeoutExpired:
        return name, "timeout", "", unsupported
    if executed.returncode != 0:
        kind = {3: "trap", 4: "unsupported", 5: "crash"}.get(executed.returncode, "exit")
        detail = (executed.stderr.strip() or str(executed.returncode))[-300:]
        found = re.search(r"at offset 0x([0-9a-f]+)", detail)
        if found:
            detail += ": " + instruction_at((folder / "test.bin").read_bytes(), int(found.group(1), 16))
        return name, kind, detail, unsupported
    state = json.loads(executed.stdout.strip().splitlines()[-1])
    problems = compare(config, state, regions)
    if problems:
        return name, "mismatch", "; ".join(problems)[:600], unsupported
    shutil.rmtree(folder, ignore_errors=True)
    return name, "pass", "", unsupported


def category_of(name):
    folder = name.split("/")[0] if "/" in name else "."
    for category, folders in Categories.items():
        if folder in folders:
            return category
    return "other"


def failing_instruction(name, result, detail):
    if result == "unsupported" and ": " in detail:
        return detail.split(": ", 1)[-1].replace("\t", " ")
    return pathlib.Path(name).stem


def known_failures(path):
    text = pathlib.Path(path).read_text() if path else subprocess.run([sys.executable, str(DEBT_FOLD), "--show", "TechnicalDebt"], capture_output=True, text=True, check=True).stdout
    names, listed = set(), False
    for line in text.splitlines():
        if line.startswith("#"):
            listed = KnownHeading in line
        elif listed and line.startswith("- "):
            names.update(re.findall(r"`([^`]+\.asm)`", line))
    return names


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("build")
    parser.add_argument("work")
    parser.add_argument("--asm", default=str(FEX_ASM))
    parser.add_argument("--suite", choices=["subset", "all"], default="subset")
    parser.add_argument("--filter", default="")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--known")
    arguments = parser.parse_args()
    build, root, work = pathlib.Path(arguments.build), pathlib.Path(arguments.asm), pathlib.Path(arguments.work)
    if not root.is_dir():
        raise SystemExit(f"{root} is missing: git submodule update --init 3rdparty/FEX")
    work.mkdir(parents=True, exist_ok=True)
    host = build_host(build, work)
    wanted = set(Subset) if arguments.suite == "subset" else set(Categories) | {"other"}
    tests = sorted(path for path in root.rglob("*.asm") if "Includes" not in path.parts and arguments.filter in str(path.relative_to(root))
                   and category_of(str(path.relative_to(root))) in wanted)
    results = []
    with concurrent.futures.ThreadPoolExecutor(arguments.jobs) as pool:
        futures = {pool.submit(run_one, path, root, build, work, host): path for path in tests}
        for future in concurrent.futures.as_completed(futures):
            try:
                results.append(future.result())
            except Exception as error:
                results.append((str(futures[future].relative_to(root)), "harness", repr(error)[:300], []))
    results.sort()
    (work / "results.json").write_text(json.dumps([{"test": n, "category": category_of(n), "result": r, "detail": d} for n, r, d, _ in results], indent=1))
    by_category = collections.defaultdict(collections.Counter)
    for name, result, _, _ in results:
        by_category[category_of(name)][result] += 1
    lines = [f"# FEX unittests/ASM on aps5-translator ({arguments.suite})", "", "| category | pass | fail | skipped |", "|---|---|---|---|"]
    for category in [c for c in list(Categories) + ["other"] if c in by_category]:
        counts = by_category[category]
        skipped = sum(v for k, v in counts.items() if k.startswith("skip"))
        lines.append(f"| {category} | {counts['pass']} | {sum(counts.values()) - counts['pass'] - skipped} | {skipped} |")
    lines += ["", "## Failures", ""]
    for category in [c for c in list(Categories) + ["other"] if c in by_category]:
        failures = [(n, r, d) for n, r, d, _ in results if category_of(n) == category and r != "pass" and not r.startswith("skip")]
        if not failures:
            continue
        lines += [f"### {category} ({len(failures)})", ""]
        for name, result, detail in failures:
            lines.append(f"- `{name}` {result}: `{failing_instruction(name, result, detail)}` {detail.split(': ', 1)[0] if result == 'unsupported' else detail[:200]}")
        lines.append("")
    (work / "summary.md").write_text("\n".join(lines))
    print("\n".join(lines[:4 + len(by_category)]))
    print(f"details: {work / 'summary.md'}")
    ran = [(name, result) for name, result, _, _ in results if not result.startswith("skip")]
    passed = sum(result == "pass" for _, result in ran)
    known = known_failures(arguments.known)
    judged = [(name, result) for name, result in ran if category_of(name) in Subset]
    new_failures = sorted(name for name, result in judged if result != "pass" and name not in known)
    new_passes = sorted(name for name, result in judged if result == "pass" and name in known)
    for name in new_failures:
        print(f"fails and is not a known failure: {name}")
    for name in new_passes:
        print(f"passes and is listed as a known failure: {name}")
    print(f"FEX asm: {passed}/{len(ran)}")
    return 1 if new_failures or new_passes else 0


if __name__ == "__main__":
    sys.exit(main())
