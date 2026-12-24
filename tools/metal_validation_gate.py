import argparse
import collections
import hashlib
import json
import math
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time
import xml.etree.ElementTree as ET


FORCED = {"ANYPS5_REQUIRE_METAL": "1", "ANYPS5_NO_SHADER_CACHE": "1", "MTL_DEBUG_LAYER": "1",
          "MTL_DEBUG_LAYER_ERROR_MODE": "nslog", "MTL_DEBUG_LAYER_WARNING_MODE": "ignore"}
VALIDATION_ON = "Metal API Validation Enabled"
LOGGED = re.compile(r"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+ .+?\[\d+:[0-9a-f]+\] (.*)")
ASSERTED = re.compile(r"-\[\S+ \S+\]:\d+: failed assertion [`'](.*)")
ADDRESS = re.compile(r"0x[0-9a-fA-F]{5,}")
KNOWN_FAILURES = Path(".github/mac-ci/ctest-known-failures.txt")
MAC_GPU_LISTS = {"all", "macos", "arm64", "metal"}


class GateError(Exception):
    pass


def positive(value):
    number = float(value)
    if not math.isfinite(number) or number <= 0:
        raise argparse.ArgumentTypeError("must be finite and positive")
    return number


def git(source, *arguments):
    return subprocess.run(["git", "-C", str(source), *arguments], capture_output=True,
                          text=True, encoding="utf-8", check=True).stdout.removesuffix("\n")


def identity(source, expected):
    if not re.fullmatch(r"[0-9a-f]{40}", expected):
        raise GateError("expected a full lowercase Git commit ID")
    root = Path(git(source, "rev-parse", "--show-toplevel"))
    if root.resolve() != source:
        raise GateError(f"{source}: must be a source worktree root")
    if git(source, "rev-parse", "HEAD") != expected:
        raise GateError(f"{source}: HEAD differs from {expected}")
    if git(source, "status", "--porcelain", "--untracked-files=normal"):
        raise GateError(f"{source}: source worktree is dirty")
    return {"source": str(source), "commit": expected}


def wait_in_slices(process, timeout):
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise subprocess.TimeoutExpired(process.args, timeout)
        try:
            return process.wait(timeout=min(remaining, 0.25))
        except subprocess.TimeoutExpired:
            pass


def run(command, log, environment, timeout):
    with log.open("w", encoding="utf-8") as output:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT,
                                   env=environment, start_new_session=True)
        try:
            return process.wait(timeout=timeout)
        finally:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait()


def cache_values(build):
    result = {}
    for line in (build / "CMakeCache.txt").read_text(encoding="utf-8-sig").splitlines():
        match = re.match(r"([^#/:][^:]*):[A-Z]+=(.*)", line)
        if match:
            result[match[1]] = match[2]
    return result


def artifact_hashes(build, tests, runtime):
    paths = set()
    for test in tests:
        command = test.get("command") or []
        working = next((Path(prop["value"]) for prop in test.get("properties", [])
                        if prop["name"] == "WORKING_DIRECTORY"), Path("."))
        if not working.is_absolute():
            working = build / working
        if not command or not (working / command[0]).is_file():
            raise GateError(f"{test['name']}: selected command is not an existing executable")
        for argument in command:
            value = argument.partition("=")[2] if argument.startswith("-D") else argument
            path = Path(value)
            if not path.is_absolute():
                path = working / path
            if path.is_file():
                paths.add(path.resolve())
    for relative in runtime:
        path = (build / relative).resolve()
        if not path.is_relative_to(build) or not path.exists():
            raise GateError(f"runtime path must exist inside the build: {relative}")
        if path.is_dir():
            for entry in path.rglob("*"):
                resolved = entry.resolve()
                if not resolved.is_relative_to(build):
                    raise GateError(f"runtime path resolves outside the build: {entry}")
                if resolved.is_file():
                    paths.add(resolved)
        else:
            paths.add(path)
    hashes = {}
    for path in sorted(paths):
        digest = hashlib.sha256()
        with path.open("rb") as source:
            while block := source.read(1024 * 1024):
                digest.update(block)
        hashes[str(path)] = digest.hexdigest()
    return hashes


def check_timeouts(tests, limit):
    for test in tests:
        for prop in test.get("properties", []):
            if prop["name"] == "TIMEOUT_AFTER_MATCH":
                raise GateError(f"{test['name']}: TIMEOUT_AFTER_MATCH can restart the requested test timeout")
            if prop["name"] == "TIMEOUT":
                value = prop["value"]
                if type(value) not in (int, float) or not 0 < value <= limit or not math.isfinite(value):
                    raise GateError(f"{test['name']}: TIMEOUT must be positive and at most {limit} seconds")


def left_out(source):
    path = source / KNOWN_FAILURES
    if not path.is_file():
        raise GateError(f"{path} is missing: without it the tests that can hang the GPU are not known; merge main into this checkout")
    fields = [line.split(maxsplit=2) for line in path.read_text(encoding="utf-8").splitlines()
              if line.strip() and not line.startswith("#")]
    patterns = [entry[1] for entry in fields if len(entry) > 1 and MAC_GPU_LISTS & set(entry[0].split(","))]
    if not patterns:
        raise GateError(f"{path} names no test that the Mac's GPU run leaves out")
    return patterns


def refuse_left_out(sources, names):
    patterns = {pattern for source in sources for pattern in left_out(source)}
    refused = sorted(name for name in names if any(re.fullmatch(pattern, name) for pattern in patterns))
    if refused:
        raise GateError(f"tests that {KNOWN_FAILURES} leaves out, some of which can hang the GPU: {', '.join(refused)}")


def validation_errors(lines):
    errors = collections.Counter()
    enabled = False
    for index, line in enumerate(lines):
        match = LOGGED.fullmatch(line) or ASSERTED.fullmatch(line)
        if not match:
            continue
        title = match.group(1).strip()
        if title == VALIDATION_ON:
            enabled = True
            continue
        details = []
        if title.endswith("Validation"):
            for line in lines[index + 1:]:
                if not line.strip("' ") or line.startswith("[") or LOGGED.fullmatch(line) or ASSERTED.fullmatch(line):
                    break
                details.append(f"{title}: {line.strip()}")
        for text in details or [title]:
            errors[ADDRESS.sub("ADDRESS", text.rstrip("'"))] += 1
    return errors, enabled


def parse_report(path, expected):
    root = ET.parse(path).getroot()
    if root.tag not in ("testsuite", "testsuites"):
        raise GateError(f"{path}: expected JUnit testsuite or testsuites")
    results, problems = {}, []
    for case in root.iter("testcase"):
        name = case.get("name")
        if not name or name in results:
            raise GateError(f"{path}: missing or duplicate testcase name")
        messages, enabled = collections.Counter(), False
        for channel in ("system-out", "system-err"):
            found, seen = validation_errors((case.findtext(channel) or "").splitlines())
            messages.update(found)
            enabled = enabled or seen
        failed = (case.find("failure") is not None or case.find("error") is not None
                  or case.find("skipped") is not None or case.get("status", "run") != "run")
        if failed or not enabled:
            problems.append(name)
        results[name] = {"diagnostics": dict(messages), "validation_enabled": enabled, "failed_or_skipped": failed}
    if set(results) != set(expected):
        problems.append("test coverage differs: missing=" + repr(sorted(set(expected) - set(results)))
                        + " extra=" + repr(sorted(set(results) - set(expected))))
    return results, problems


def compare(iterations):
    counts = {name: collections.defaultdict(collections.Counter) for name in ("baseline", "candidate")}
    problems = []
    for iteration in iterations:
        if iteration["returncode"] or iteration["problems"]:
            problems.append({"side": iteration["side"], "iteration": iteration["iteration"],
                             "returncode": iteration["returncode"], "problems": iteration["problems"]})
        for test, result in iteration["tests"].items():
            counts[iteration["side"]][test].update(result["diagnostics"])
    new = {test: sorted(set(messages) - set(counts["baseline"][test]))
           for test, messages in counts["candidate"].items()
           if set(messages) - set(counts["baseline"][test])}
    return {"counts": {side: {test: dict(messages) for test, messages in tests.items()}
                       for side, tests in counts.items()}, "new_diagnostics": new, "problems": problems,
            "exit_code": int(bool(new or problems))}


def save(output, report):
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = argparse.ArgumentParser(description="Build and repeatedly compare focused GPU CTests under Metal API validation on two pinned clean worktrees")
    parser.add_argument("--baseline", nargs=2, required=True, metavar=("SOURCE", "COMMIT"))
    parser.add_argument("--candidate", nargs=2, required=True, metavar=("SOURCE", "COMMIT"))
    parser.add_argument("--output", type=Path, required=True, help="new directory outside both source worktrees")
    parser.add_argument("--target", action="append", required=True, help="explicit CMake build target; repeat as needed")
    parser.add_argument("--tests", required=True, help="CTest regular expression; both builds must select the same nonempty test-name set")
    parser.add_argument("--repeat", type=int, default=2)
    parser.add_argument("--timeout", type=positive, default=600, help="outer timeout per configure/build/CTest command")
    parser.add_argument("--test-timeout", type=positive, default=30)
    parser.add_argument("--cmake-arg", action="append", default=[], help="shared -D cache definition, passed as --cmake-arg=-DNAME=VALUE")
    parser.add_argument("--runtime", action="append", default=[], help="build-relative runtime file/directory to hash before and after tests")
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--ctest", default="ctest")
    args = parser.parse_args(argv)
    if args.repeat <= 0:
        parser.error("--repeat must be positive")
    if args.test_timeout > 30:
        parser.error("--test-timeout must be at most 30 seconds")
    if any(not re.fullmatch(r"-D[A-Za-z_][A-Za-z0-9_]*(?::[A-Z]+)?=.*", value) for value in args.cmake_arg):
        parser.error("--cmake-arg accepts only -D cache definitions")
    report = {"status": "incomplete", "iterations": [], "builds": {},
              "limits": "Only API validation runs, not shader validation. Only selected command files and explicit --runtime paths are hashed; other dynamic dependencies are not inventoried."}
    created = False
    try:
        output = args.output.resolve()
        sources = {side: (Path(values[0]).resolve(), values[1])
                   for side, values in (("baseline", args.baseline), ("candidate", args.candidate))}
        for source, expected in sources.values():
            identity(source, expected)
            if output.is_relative_to(source) or source.is_relative_to(output):
                raise GateError("output and source worktrees must be separate trees")
        output.mkdir(parents=True, exist_ok=False)
        created = True
        environment = {**{key: value for key, value in os.environ.items() if not key.startswith("MTL_")}, **FORCED}
        report["environment"] = {key: environment[key] for key in FORCED}
        report["options"] = {"targets": args.target, "tests": args.tests, "repeat": args.repeat,
                             "cmake_args": args.cmake_arg, "runtime": args.runtime}
        listings, hashes, contexts = {}, {}, {}
        for side, (source, expected) in sources.items():
            directory = output / side
            directory.mkdir()
            build = directory / "build"
            commands = [[args.cmake, "-S", str(source), "-B", str(build), "-G", "Ninja",
                         *args.cmake_arg, "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON"],
                        [args.cmake, "--build", str(build), "--target", *args.target]]
            record = report["builds"][side] = {**identity(source, expected), "commands": commands}
            save(output, report)
            for index, command in enumerate(commands):
                if run(command, directory / f"build-{index}.log", environment, args.timeout):
                    raise GateError(f"{side}: configure/build failed; see retained log")
            cache = cache_values(build)
            if Path(cache["CMAKE_HOME_DIRECTORY"]).resolve() != source:
                raise GateError(f"{side}: CMake source attribution differs")
            contexts[side] = {key: value for key, value in cache.items()
                              if key in ("CMAKE_GENERATOR", "CMAKE_BUILD_TYPE")
                              or re.fullmatch(r"CMAKE_(?:C|CXX)_COMPILER|CMAKE_(?:C|CXX|EXE_LINKER|SHARED_LINKER)_FLAGS(?:_RELEASE)?", key)}
            record["configuration"] = contexts[side]
            record["compiler_metadata"] = {}
            for path in (build / "CMakeFiles").glob("*/CMake*Compiler.cmake"):
                metadata = path.read_text(encoding="utf-8")
                record["compiler_metadata"][str(path.relative_to(build))] = re.findall(
                    r'set\((CMAKE_(?:C|CXX)_COMPILER_(?:ID|VERSION)) "([^"]*)"\)', metadata)
                contexts[side].update(record["compiler_metadata"][str(path.relative_to(build))])
            listing = directory / "tests.json"
            if run([args.ctest, "--test-dir", str(build), "-R", args.tests, "--show-only=json-v1"],
                   listing, environment, args.timeout):
                raise GateError(f"{side}: cannot list selected tests")
            tests = json.loads(listing.read_text(encoding="utf-8"))["tests"]
            names = [test["name"] for test in tests]
            if not names or len(names) != len(set(names)):
                raise GateError(f"{side}: expected nonempty unique test names")
            refuse_left_out([path for path, _ in sources.values()], names)
            check_timeouts(tests, args.test_timeout)
            for test in tests:
                for prop in test.get("properties", []):
                    if prop["name"] in ("ENVIRONMENT", "ENVIRONMENT_MODIFICATION"):
                        for setting in prop["value"]:
                            key, _, value = setting.partition("=")
                            if (key in FORCED or key.startswith("MTL_")) and (prop["name"] == "ENVIRONMENT_MODIFICATION" or value != environment.get(key)):
                                raise GateError(f"{test['name']}: test property overrides required environment {key}")
            listings[side] = tests
            record["tests"] = tests
            hashes[side] = artifact_hashes(build, tests, args.runtime)
            record["artifact_sha256"] = hashes[side]
            identity(source, expected)
        if contexts["baseline"] != contexts["candidate"]:
            raise GateError("compiler/build configuration differs between the two builds")
        names = {test["name"] for test in listings["baseline"]}
        if names != {test["name"] for test in listings["candidate"]}:
            raise GateError("selected test-name sets differ between builds")
        for iteration in range(1, args.repeat + 1):
            for side in (("baseline", "candidate") if iteration % 2 else ("candidate", "baseline")):
                directory = output / side
                junit = directory / f"iteration-{iteration}.xml"
                command = [args.ctest, "--test-dir", str(directory / "build"), "-R", args.tests, "-V", "--parallel", "1",
                           "--test-output-size-passed", "0", "--test-output-size-failed", "0",
                           "--timeout", str(args.test_timeout), "--output-junit", str(junit)]
                code = run(command, directory / f"iteration-{iteration}.log", environment, args.timeout)
                tests, problems = parse_report(junit, names)
                report["iterations"].append({"side": side, "iteration": iteration, "command": command,
                                              "returncode": code, "tests": tests, "problems": problems})
                save(output, report)
        for side, (source, expected) in sources.items():
            identity(source, expected)
            if artifact_hashes(output / side / "build", listings[side], args.runtime) != hashes[side]:
                raise GateError(f"{side}: selected command/runtime artifacts changed during testing")
        report.update(compare(report["iterations"]))
        report["status"] = "complete"
        save(output, report)
        print(f"{len(names)} tests, {args.repeat} iterations per build; report: {output / 'report.json'}")
        return report["exit_code"]
    except (GateError, OSError, RuntimeError, ValueError, KeyError, ET.ParseError, subprocess.SubprocessError) as error:
        report["error"] = str(error)
        report["exit_code"] = 2
        if created:
            save(output, report)
        print(f"validation gate: {error}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        report["exit_code"] = 130
        if created:
            save(output, report)
        return 130


if __name__ == "__main__":
    sys.exit(main())
