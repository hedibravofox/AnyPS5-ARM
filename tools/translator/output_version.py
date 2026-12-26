"""Says whether two builds of aps5-translator write the same objects, so that a game keeps its finished translation.

    python3 tools/translator/output_version.py check --build <translator build>
    python3 tools/translator/output_version.py record --build <translator build> [--raise]
    python3 tools/translator/output_version.py decide --build <translator build> --base <checkout>
    python3 tools/translator/output_version.py compare --build <translator build> --base <checkout> --base-build <its translator build> <folder>...
    python3 tools/translator/output_version.py compare-title --build <translator build> --base <checkout> --base-build <its translator build> --work <dir>

output_version.json beside this script holds the version of the translator's output and a checksum of
everything that decides it: the repository files the translator was built from, as the build itself lists
them, LLVM, the C++ compiler and the macOS SDK with its standard library, and how
tools/package_native_title.py starts the translator. Paths and the Mac are not in it.

check fails when the checksum is not the recorded one. The change then needs a decision: `record --raise`
when objects change, or may change, and `record` when they stay the same. Every raise makes all installed
games translate again; an output wrongly called the same keeps faulty code. When in doubt, raise.

decide prints what a pull request did: "same" inputs, a "raised" version, or "compare" when the inputs
changed and the version did not. compare then translates every ELF below the folders with both builds and
fails at a difference; discovery files count. compare-title does so with parts of a prepared game: the first
part, the one with the largest function and two others, or --all of them.

A build of the base with today's tools shows nothing about a new compiler, SDK or LLVM. --base-build can
therefore also be the translator folder of a toolkit that was made from the base commit."""
import argparse
import concurrent.futures
import hashlib
import json
import os
import plistlib
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import package_native_title as packager

RECORD = "tools/translator/output_version.json"
CAPSTONE = "3rdparty/capstone"
CMAKE_FILES = ["tools/translator/CMakeLists.txt", f"{CAPSTONE}/CMakeLists.txt"]
DIGEST = re.compile(r"[0-9a-f]{64}")
Failure = packager.Failure


class Record:
    def __init__(self, version, inputs, formerly, tools):
        self.version, self.inputs, self.formerly, self.tools = version, inputs, formerly, tools

    @classmethod
    def read(cls, root):
        """The record of a checkout, or None when it is missing or not readable as one."""
        try:
            data = json.loads((root / RECORD).read_text(encoding="utf-8"))
            version, inputs, formerly, tools = data["version"], data["inputs"], data["formerly"], data["tools"]
            sound = type(version) is int and version > 0 and DIGEST.fullmatch(inputs) and type(formerly) is list and all(DIGEST.fullmatch(digest) for digest in formerly) and type(tools) is dict
        except (OSError, ValueError, KeyError, TypeError):
            return None
        return cls(version, inputs, formerly, tools) if sound else None

    def write(self, root):
        (root / RECORD).write_text(json.dumps({"version": self.version, "inputs": self.inputs, "tools": self.tools, "formerly": self.formerly}, indent=2) + "\n", encoding="utf-8")


class Build:
    """A finished Ninja build of tools/translator."""

    def __init__(self, folder):
        self.folder = Path(os.path.abspath(folder))
        cache = self.folder / "CMakeCache.txt"
        if not cache.is_file():
            raise Failure(f"{self.folder} is no build folder of tools/translator")
        self.cache = dict(re.findall(r"^([^:#/\n]+):[A-Z]+=(.*)$", cache.read_text(encoding="utf-8"), re.M))
        source = self.cache.get("CMAKE_HOME_DIRECTORY", "")
        if not source.endswith("/tools/translator") or self.cache.get("CMAKE_GENERATOR") != "Ninja":
            raise Failure(f"{self.folder} is no Ninja build of tools/translator")
        self.root = Path(source).parents[1]

    def ninja(self, *arguments):
        result = subprocess.run([self.cache.get("CMAKE_MAKE_PROGRAM", "ninja"), "-C", str(self.folder), *arguments], capture_output=True, text=True)
        if result.returncode != 0:
            raise Failure(f"ninja {' '.join(arguments)} failed in {self.folder}: {result.stderr.strip() or result.stdout.strip()}")
        return result.stdout

    def tools(self, listed):
        """LLVM, the compiler and the SDK. A compiler that is no longer the one the build started with is refused."""
        file = self.folder / "built-with.txt"
        lines = file.read_text(encoding="utf-8").splitlines() if file.is_file() else []
        if len(lines) != 2 or not re.match(r"\d+\.\d+\.\d+", lines[0]) or not re.search(r"version \d", lines[1]):
            raise Failure(f"{self.folder} does not say which LLVM and compiler it uses; configure it again")
        if self.compiler() != lines[1]:
            raise Failure(f"the compiler is another one than when {self.folder} was configured; build it from scratch")
        return {"llvm": lines[0], "compiler": lines[1], "sdk": sdk_version(listed)}

    def compiler(self):
        result = subprocess.run([self.cache.get("CMAKE_CXX_COMPILER", "c++"), "--version"], capture_output=True, text=True)
        return result.stdout.partition("\n")[0]

    def listed(self):
        if "no work to do" not in self.ninja("-n", "aps5-translator"):
            raise Failure(f"aps5-translator in {self.folder} is older than its sources; build it first")
        inputs = [line for line in self.ninja("-t", "inputs", "aps5-translator").splitlines() if line]
        objects = [path for path in inputs if path.endswith(".o")]
        if not objects:
            raise Failure(f"ninja names no object of aps5-translator in {self.folder}")
        listed = self.ninja("-t", "deps", *objects)
        if listed.count("(VALID)") != len(objects):
            raise Failure(f"ninja does not know what every object of aps5-translator was built from; build {self.folder} from scratch")
        headers = [line[4:] for line in listed.splitlines() if line.startswith("    ")]
        return [path for path in inputs if not path.endswith((".o", ".a"))] + headers

    def files(self, listed):
        return repository_files(self.root, self.folder, listed) | set(CMAKE_FILES)


def sdk_version(listed):
    """The version and build of the one macOS SDK among the listed files."""
    folders = {os.path.realpath(match.group()) for match in (re.match(r"/.*?\.sdk(?=/)", path) for path in listed) if match}
    if len(folders) != 1:
        raise Failure(f"the translator's build names {len(folders)} macOS SDKs, not one")
    folder = Path(folders.pop())
    try:
        version = json.loads((folder / "SDKSettings.json").read_text(encoding="utf-8"))["Version"]
        with (folder / "System/Library/CoreServices/SystemVersion.plist").open("rb") as file:
            return f"{version} ({plistlib.load(file)['ProductBuildVersion']})"
    except (OSError, ValueError, KeyError, plistlib.InvalidFileException) as error:
        raise Failure(f"{folder} does not say which SDK it is: {error}") from error


def repository_files(root, build, listed):
    """The listed files that belong to the repository, relative to it. Everything else comes with the Mac."""
    capstone = os.path.realpath(root / CAPSTONE)
    places = [(capstone, CAPSTONE), (os.path.realpath(build), None), (os.path.abspath(build), None), (os.path.realpath(root), ""), (os.path.abspath(root), "")]
    found = set()
    for name in listed:
        lexical = os.path.normpath(os.path.join(build, name))
        if os.path.isdir(lexical):
            continue
        for path in (lexical, os.path.realpath(lexical)):
            place = next(((folder, prefix) for folder, prefix in places if path.startswith(folder + os.sep)), None)
            if place is None:
                continue
            if place[1] is None:
                if os.path.isfile(path):
                    raise Failure(f"aps5-translator is built from a generated file, {path}, which the checksum does not cover")
                break
            found.add(os.path.join(place[1], os.path.relpath(path, place[0])))
            break
    return found


def packager_settings():
    """How the packager starts the translator, learned from a made-up title: the environment and the split."""
    def program(code):
        header = bytearray(64)
        header[:4] = packager.ELF_MAGIC
        header[32], header[56] = 64, 1
        return bytes(header) + packager.struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, code, code, 0x4000)

    with tempfile.TemporaryDirectory() as scratch:
        work = Path(scratch)
        (work / "inputs").mkdir()
        (work / "objects").mkdir()
        modules = {"eboot": 64 << 20, "small": 1 << 20, "large": 9 << 20}
        for name, code in modules.items():
            (work / "inputs" / f"{name}.elf").write_bytes(program(code))
        (work / "title.json").write_text(json.dumps({"titleId": "X", "modules": [{"name": name, "elf": f"{name}.elf"} for name in modules]}))
        jobs = packager.translation_jobs(work, packager.planned_split(work, packager.EBOOT_SHARDS))
        plain = {name: [[part.replace(scratch, "") for part in command], {key: value.replace(scratch, "") for key, value in environment.items()}] for name, (command, environment) in jobs.items()}
    return {"environment": packager.TRANSLATOR_ENVIRONMENT, "jobs": plain}


def checksum(root, files, tools, settings):
    contents = {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in files}
    return hashlib.sha256(json.dumps({"files": contents, "tools": tools, "settings": settings}, sort_keys=True).encode()).hexdigest()


def measured(build):
    """The checksum of a build's inputs, and its tools."""
    listed = build.listed()
    tools = build.tools(listed)
    return checksum(build.root, build.files(listed), tools, packager_settings()), tools


def inputs_of(build):
    return measured(build)[0]


def toolkit_text(record, inputs):
    """What the toolkit says about its translator's output. Only a build of exactly the recorded inputs may
    share a version with others; any other output matches itself alone."""
    if record is None or record.inputs != inputs:
        return f"output {record.version if record else 0}+{inputs}\n"
    return "".join([f"output {record.version}\n", *(f"formerly {digest}\n" for digest in record.formerly)])


def decision(base, head, inputs):
    if head is None or head.inputs != inputs:
        raise Failure("the record does not name what this translator was built from")
    if base is None:
        return "new"
    if head.version < base.version:
        raise Failure(f"the output's version goes back from {base.version} to {head.version}")
    if head.version > base.version:
        if head.formerly:
            raise Failure("a raised version cannot name former translators: their output is another one")
        return "raised"
    return "same" if head.inputs == base.inputs else "compare"


def settings_of(root):
    script = root / "tools/translator/output_version.py"
    result = subprocess.run([sys.executable, "-B", str(script), "settings"], capture_output=True, text=True)
    if result.returncode != 0:
        raise Failure(f"{script} does not name the packager's settings: {result.stderr.strip()}")
    return json.loads(result.stdout)


def translate_once(translator, elf, output, options, environment, timeout):
    clean = {key: value for key, value in os.environ.items() if not key.startswith("APS5_")}
    result = subprocess.run(["nice", "-n", "19", str(translator), str(elf), str(output), *options], capture_output=True, env={**clean, **environment}, timeout=timeout)
    return hashlib.sha256(output.read_bytes()).hexdigest() if result.returncode == 0 and output.is_file() else f"exit {result.returncode}"


def compare_part(translators, environments, scratch, part, timeout):
    """The digests of one part from both translators. A part is (label, ELF, options, environment)."""
    label, elf, options, extra = part
    digests = []
    for side, (translator, environment) in enumerate(zip(translators, environments)):
        with tempfile.TemporaryDirectory(dir=scratch) as folder:
            digests.append(translate_once(translator, elf, Path(folder) / "part", options, {**environment, **extra}, timeout))
    return label, *digests


def compare_parts(translators, environments, parts, jobs, timeout, every):
    """Whether both translators write the same. `every` part must then have an object: a part that neither
    translates shows nothing, which only the test programs may contain."""
    different = translated = neither = 0
    with tempfile.TemporaryDirectory() as scratch, concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for label, before, after in pool.map(lambda part: compare_part(translators, environments, scratch, part, timeout), parts):
            failed = before.startswith("exit") and after.startswith("exit")
            translated += before == after and not failed
            neither += failed
            if failed:
                print(f"NEITHER {label}: {before} before, {after} now", flush=True)
            if before != after:
                different += 1
                print(f"DIFFERENT {label}: {before} before, {after} now", flush=True)
            elif jobs == 1 and not failed:
                print(f"same {label}: {before}", flush=True)
    print(f"Translator output: {len(parts)} parts, {translated} identical objects, {different} different, {neither} that neither translated")
    return translated > 0 and different == 0 and not (every and neither)


def is_guest_program(path):
    with path.open("rb") as file:
        header = file.read(20)
    return header[:4] == packager.ELF_MAGIC and header[4:5] == b"\x02" and header[16:18] != b"\x01\0" and header[18:20] == b"\x3e\0"


def fixture_parts(folders):
    parts = []
    for elf in sorted(path for folder in folders for path in folder.rglob("*.elf") if path.is_file() and is_guest_program(path)):
        module = {} if elf.stem == "eboot" else {"APS5_TRANSLATOR_MODULE": elf.stem}
        for options, shard in (([], None), (["--discover"], None), ([], "0/2"), ([], "1/2")):
            environment = {**module, **({"APS5_TRANSLATOR_SHARD": shard} if shard else {})}
            parts.append((" ".join([str(elf), *options, *([shard] if shard else [])]), elf, options, environment))
    return parts


def chosen_shards(sizes):
    """The first shard, the one with the largest function, and two between."""
    largest = max(range(len(sizes)), key=lambda shard: max(sizes[shard], default=0))
    return sorted({0, largest, len(sizes) // 3, 2 * len(sizes) // 3})


def title_parts(work, objects, everything):
    """The parts of a prepared game to compare, split as the packager splits it."""
    jobs = packager.translation_jobs(work, packager.planned_split(work, packager.EBOOT_SHARDS))
    discoveries, sizes, parts = {}, {}, []
    for name, (command, environment) in jobs.items():
        if "--discover" in command:
            parts.append((name, Path(command[0]), ["--discover"], environment))
            discoveries[environment.get("APS5_TRANSLATOR_MODULE", "")] = (name, command, environment)
    for name, (command, environment) in jobs.items():
        if "--discover" in command:
            continue
        shard = environment.get("APS5_TRANSLATOR_SHARD")
        if shard is None:
            parts.append((name, Path(command[0]), [], environment))
            continue
        module, (index, count) = environment.get("APS5_TRANSLATOR_MODULE", ""), map(int, shard.split("/"))
        discovery = objects / f"{discoveries[module][0]}.bin"
        if module not in sizes:
            sizes[module] = packager.shard_functions(discovery, count)
        if everything or index in chosen_shards(sizes[module]):
            parts.append((name, Path(command[0]), [], {**environment, "APS5_TRANSLATOR_DISCOVERY": str(discovery)}))
    return parts


def discover_title(translator, work, objects, environment):
    jobs = packager.translation_jobs(work, packager.planned_split(work, packager.EBOOT_SHARDS))
    for name, (command, extra) in jobs.items():
        if "--discover" in command:
            outcome = translate_once(translator, Path(command[0]), objects / f"{name}.bin", ["--discover"], {**environment, **extra}, None)
            if outcome.startswith("exit"):
                raise Failure(f"{name} of {work}: {outcome}")


def both_sides(arguments):
    """Both translators and the environments their packagers give them, after a look at the split."""
    base = arguments.base.resolve()
    before, after = settings_of(base), packager_settings()
    if before["jobs"] != after["jobs"]:
        raise Failure("the packager splits or names the parts differently now; raise the output's version")
    new = Build(arguments.build)
    new.listed()
    return (base_translator(arguments.base_build, base), new.folder / "aps5-translator"), (before["environment"], after["environment"])


def base_translator(folder, base):
    """The base commit's translator, from a toolkit or from a build."""
    if (folder / "output.txt").is_file():
        former = Record.read(base)
        if former is None or (folder / "output.txt").read_text(encoding="utf-8") != toolkit_text(former, former.inputs):
            raise Failure(f"{folder} is not the translator {base} records")
        return folder.resolve() / "aps5-translator"
    old = Build(folder)
    if old.root.resolve() != base:
        raise Failure(f"{old.folder} was not built from {base}")
    old.listed()
    return old.folder / "aps5-translator"


NEW_TOOLS = "CI builds both translators with the new tools, so only a comparison with a toolkit made before shows that the objects stay the same."


def described(tools):
    return ", ".join(f"{name} {value}" for name, value in tools.items())


def check(arguments):
    build = Build(arguments.build)
    (inputs, tools), record = measured(build), Record.read(build.root)
    print(f"the translator's inputs: {inputs}, built with {described(tools)}")
    if record is not None and record.inputs == inputs:
        print(f"output version {record.version}")
        return 0
    print(f"{RECORD} {'cannot be read' if record is None else f'names {record.inputs}'}. If the objects change, or may change, run\n"
          f"    python3 tools/translator/output_version.py record --build <translator build> --raise\n"
          f"and without --raise only when they stay the same, which CI and a comparison on real games must then show.", file=sys.stderr)
    if record is not None and record.tools != tools:
        print(f"The record was made with {described(record.tools)}. {NEW_TOOLS}", file=sys.stderr)
    return 1


def record(arguments):
    build = Build(arguments.build)
    (inputs, tools), current = measured(build), Record.read(build.root)
    if current is None and not arguments.raise_version:
        raise Failure(f"{RECORD} cannot be read, so nothing says that the output is the same; use --raise with --version")
    if arguments.version is not None and (arguments.version < 1 or not arguments.raise_version or (current is not None and arguments.version <= current.version)):
        raise Failure("--version needs --raise and a number above the present one")
    if current is None and arguments.version is None:
        raise Failure(f"{RECORD} cannot be read; name the new version with --version")
    if arguments.raise_version:
        current = Record(arguments.version or current.version + 1, inputs, [], tools)
    else:
        current.inputs, current.tools = inputs, tools
    current.write(build.root)
    print(f"output version {current.version}, inputs {inputs}")
    return 0


def decide(arguments):
    build = Build(arguments.build)
    base, head = Record.read(arguments.base), Record.read(build.root)
    choice = decision(base, head, inputs_of(build))
    if choice == "compare" and base.tools != head.tools:
        print(f"::warning::LLVM, the compiler or the SDK changed. {NEW_TOOLS}", file=sys.stderr)
    print(choice)
    return 0


def compare(arguments):
    translators, environments = both_sides(arguments)
    parts = fixture_parts(arguments.folders)
    if not parts:
        raise Failure(f"no guest program below {' '.join(map(str, arguments.folders))}")
    return 0 if compare_parts(translators, environments, parts, arguments.jobs, 900, False) else 1


def compare_title(arguments):
    translators, environments = both_sides(arguments)
    work = arguments.work.resolve()
    with tempfile.TemporaryDirectory() as scratch:
        objects = Path(scratch)
        discover_title(translators[1], work, objects, environments[1])
        parts = title_parts(work, objects, arguments.all)
        if arguments.only:
            parts = [part for part in parts if part[0] in arguments.only]
            if len(parts) != len(set(arguments.only)):
                raise Failure(f"{work} has no such part among those chosen; --all chooses every part")
        return 0 if compare_parts(translators, environments, parts, arguments.jobs, None, True) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    steps = parser.add_subparsers(dest="step", required=True)
    steps.add_parser("settings").set_defaults(action=lambda _: print(json.dumps(packager_settings())) or 0)
    for name, action in (("check", check), ("record", record), ("decide", decide), ("compare", compare), ("compare-title", compare_title)):
        step = steps.add_parser(name)
        step.add_argument("--build", required=True, type=Path)
        step.set_defaults(action=action)
        if name == "record":
            step.add_argument("--raise", dest="raise_version", action="store_true")
            step.add_argument("--version", type=int, help="the new version, by default the next number")
        if name in ("decide", "compare", "compare-title"):
            step.add_argument("--base", required=True, type=Path, help="a checkout of the commit to compare with")
        if name in ("compare", "compare-title"):
            step.add_argument("--base-build", required=True, type=Path)
            step.add_argument("--jobs", type=int, default=1)
        if name == "compare":
            step.add_argument("folders", nargs="+", type=Path)
        if name == "compare-title":
            step.add_argument("--work", required=True, type=Path, help="a folder package_native_title.py prepared")
            step.add_argument("--all", action="store_true", help="every part, not a choice")
            step.add_argument("--only", nargs="+", help="only these parts, by job name")
    arguments = parser.parse_args()
    try:
        return arguments.action(arguments)
    except Failure as failure:
        print(failure, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
