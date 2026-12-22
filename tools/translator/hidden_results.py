"""Writes the table of engine exports that return through a hidden result pointer.

    python3 tools/translator/hidden_results.py <arm64 engine build dir> <output .c> [--report <file>] [--libraries <name>...]

A System V caller passes the result buffer of such an export in rdi and finds it again in rax; an
Apple arm64 callee takes it in x8 and its other arguments from x0. The translator runtime calls the
exports this table names through aps5_host_bridge_result (runtime/HostBridge.S). The table comes from
the compiler: each library source is compiled to LLVM IR for arm64 and for x86-64 with its own build
command, and an export is listed when both lower its result to an sret parameter. Exports whose two
lowerings disagree in a way the bridge does not translate are written to the report."""
import argparse
import concurrent.futures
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
LOCAL = {"internal", "private", "hidden", "linkonce", "linkonce_odr", "weak", "weak_odr", "available_externally"}
RESULT = re.compile(r"(\{[^}]*\}|\[[^\]]*\]|<[^>]*>|\S+)\s*$")
FLOAT_AGGREGATE = re.compile(r"^\[[2-4] x (float|double)\]$|^\{ (float|double)(, (float|double)){1,3} \}$")


def commands(build, names):
    database = build / "compile_commands.json"
    if not database.exists():
        listing = subprocess.run(["ninja", "-C", str(build), "-t", "compdb"], capture_output=True, text=True, check=True).stdout
        database.write_text(listing)
    source = Path(next(line.split("=", 1)[1] for line in (build / "CMakeCache.txt").read_text().splitlines() if line.startswith("CMAKE_HOME_DIRECTORY:")))
    roots = [str(source / "core/libs/prx" / name) + os.sep for name in names] if names else [str(source / "core/libs/prx") + os.sep]
    for entry in json.loads(database.read_text()):
        file = str(Path(entry["directory"], entry["file"]).resolve())
        if file.startswith(tuple(roots)) and "/tests/" not in file and file.endswith((".c", ".cc", ".cpp")):
            yield entry


def lowered(entry, architecture):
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
    for index, argument in enumerate(kept[:-1]):
        if argument == "-arch":
            kept[index + 1] = architecture
    kept += ["-S", "-emit-llvm", "-O0", "-w", "-o", "-"]
    for _ in range(2):
        result = subprocess.run(kept, cwd=entry["directory"], capture_output=True, text=True)
        if result.returncode == 0:
            break
    else:
        return None
    functions = {}
    for line in result.stdout.splitlines():
        match = DEFINE.match(line)
        if not match or LOCAL & set(match.group("attributes").split()):
            continue
        functions[match.group("name")] = {
            "sret": " sret(" in match.group("parameters"),
            "byval": " byval(" in match.group("parameters"),
            "result": RESULT.search(match.group("attributes")).group(1),
        }
    return functions


def compare(entry):
    arm64 = lowered(entry, "arm64")
    x86 = lowered(entry, "x86_64")
    return entry["file"], arm64, x86


def export_name(name):
    if name.endswith("_nid_no_patch"):
        return None
    return name[: -len("_nid_postfix")] if name.endswith("_nid_postfix") else name


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--libraries", nargs="*", default=[])
    arguments = parser.parse_args()
    hidden, problems, unbuilt = {}, [], []
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for file, arm64, x86 in pool.map(compare, list(commands(arguments.build.resolve(), arguments.libraries))):
            if arm64 is None or x86 is None:
                unbuilt.append(f"{file}: {'arm64' if arm64 is None else 'x86-64'} IR failed")
                continue
            for name, host in arm64.items():
                exported = export_name(name)
                guest = x86.get(name)
                if exported is None or guest is None:
                    continue
                if host["sret"] and guest["sret"]:
                    hidden[nid(exported)] = exported
                elif host["sret"] != guest["sret"]:
                    problems.append(f"{exported}: hidden result on {'arm64' if host['sret'] else 'x86-64'} only ({file})")
                elif guest["byval"]:
                    problems.append(f"{exported}: aggregate argument in x86-64 stack memory ({file})")
                elif FLOAT_AGGREGATE.match(host["result"]) and host["result"] != guest["result"]:
                    problems.append(f"{exported}: floating-point aggregate result in arm64 vector registers ({file})")
    with arguments.output.open("w") as out:
        out.write("const char* const aps5_hidden_result_exports[] = {\n")
        for key in sorted(hidden):
            out.write(f'    "{key}",\n')
        out.write("    0,\n};\n")
    if arguments.report:
        arguments.report.write_text("".join(f"{line}\n" for line in sorted(problems) + sorted(unbuilt)))
    print(f"{len(hidden)} hidden-result exports written to {arguments.output}; {len(problems)} other ABI differences, {len(unbuilt)} sources not lowered")


if __name__ == "__main__":
    main()
