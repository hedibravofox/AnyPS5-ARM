import argparse
import json
import os
import re
import subprocess
import sys
from html import escape
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIBRARIES = Path("core/libs/prx")
AGC = Path("core/libs/prx/libSceAgcDriver")
RECOMPILER = Path("core/shader/recompiler")
WORKFLOW = Path(".github/workflows/anytogether-ci.yml")
KNOWN_FAILURES = Path(".github/anytogether-ci/ctest-known-failures.txt")
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc", ".inl", ".m", ".mm", ".S", ".s"}
STATES = {
    "original": ("To do", "\u25cb"),
    "direct": ("Done", "\u2714"),
    "progress": ("In progress", "\u25d0"),
    "waiting": ("Done, waiting to merge", "\u25d1"),
    "removed": ("Removed", "\u2715"),
}
GRAPHICS_START = {"commit": "35044d7b3cd", "date": "2026-12-22", "calls": 1477}
OPERATIONS = Path(__file__).resolve().parent / "fork_progress_operations.txt"
PLATFORM_START = {"commit": "5c5e3697d76", "date": "2026-12-19", "linux": 6485, "x86_64": 2114}
VULKAN_CALL = re.compile(
    r'(?:<\s*PFN_vk\w+\s*>\s*\(|\b(?:\w*(?:Proc|Function|Resolved)|lookup|tracked|function|resolver)\s*\()[^()";]*"vk[A-Z]\w*"'
    r'|(?<![\w"&:.>])vk[A-Z]\w*\s*\(')
NATIVE_VULKAN_CALL = re.compile(r"\bNative(?:Function|Resolved)\s*(?:<[^<>;\"]*>)?\s*\([^()\";]*\"vk[A-Z]\w*\"")
METAL_CALL = re.compile(r"\bMetal::(?!VulkanOnMetal|NativeDeviceFunction\b|ActiveTestHooks\b)[A-Z]\w*\s*\(")
MSL_CASES = re.compile(r"((?:case\s+IrOpcode::\w+\s*:\s*)+)(?!\s*(?:return\s+(?:true|false|std::nullopt)\s*;|throw\b|case\b))")
OPCODE = re.compile(r"IrOpcode::(\w+)")
REFUSAL = re.compile(r"\bthrow\s+MslNotYet\s*\(")
MSL_SWITCH = re.compile(r"mslModules\s*=\s*\[\]\s*\{[^}]*getenv\(\"APS5_SHADER_BACKEND\"\);[^}]*backend\s*==\s*nullptr\s*\|\|[^;?}]*\?\s*\"(msl|spirv)\"\s*:\s*backend;[^}]*return\s+chosen\s*==\s*\"msl\";")
MSL_STAGES = re.compile(r"if\s*\(\s*request\.target\.mslModules\s*\)\s*\{\s*const char\*\s*kind\s*=([^;]*);")
LINE_COMMENT = re.compile(r"//[^\n]*")
CONDITION = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")
PLATFORMS = {
    "linux": re.compile(r"__linux__|\bLINUX\b"),
    "x86_64": re.compile(r"__x86_64__|_M_X64|__i386__"),
    "windows": re.compile(r"\b_WIN32\b|\b_WIN64\b|_MSC_VER"),
    "arm64": re.compile(r"__aarch64__|__arm64__|_M_ARM64"),
}
ARM64_JOB = "Engine (macOS arm64, native)"
TRANSLATOR = "tools/translator"
FEX_WORKFLOW = "translator-tests.yml"
FEX_JOB = "Translator (macOS arm64, FEX instruction tests)"
FEX_SUMMARY = re.compile(r"^(?:\S+Z )?FEX asm: (\d+)/(\d+)\s*$", re.MULTILINE)
FIXTURE_SUMMARY = re.compile(r"^(?:\S+Z )?Native fixtures: (\d+)/(\d+)\s*$", re.MULTILINE)
CTEST_SUMMARY = re.compile(r"\d+% tests passed(?:, (\d+) tests? failed)? out of (\d+)\s*$")
NOT_RUN = re.compile(r"^(?:\S+Z )?\s*\d+ - \S+ \((?:Skipped|Disabled|Not Run)\)\s*$")
LISTED_TEST = re.compile(r"^\s*Test\s+#\d+: (\S+)")
REGISTERED = re.compile(r"^(?:\S+Z )?Registered tests: ordinary (\d+) \(known failures (\d+), could hang (\d+), window (\d+)\), GPU (\d+) \(known failures (\d+), could hang (\d+), window (\d+)\)\s*$", re.MULTILINE)
ESCAPES = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
READ_ERRORS = (OSError, subprocess.SubprocessError, ValueError, KeyError, IndexError, TypeError)


def sources(root, directory):
    base = root / directory
    if not base.is_dir():
        return []
    return sorted(p for p in base.rglob("*") if p.is_file() and p.suffix in SOURCE_SUFFIXES and "tests" not in p.relative_to(root).parts)


def read(path):
    return path.read_text(encoding="utf-8", errors="replace")


def within(path, directory):
    return path.parts[:len(directory.parts)] == directory.parts


def library_names(root):
    base = root / LIBRARIES
    return sorted(p.name for p in base.iterdir() if (p / "CMakeLists.txt").is_file()) if base.is_dir() else []


def gh(*args):
    return subprocess.run(["gh", *args], capture_output=True, text=True, check=True, timeout=120).stdout


def job_log(repository, job):
    path = "repos/" + repository + "/actions/jobs/" + str(job) + "/logs"
    try:
        log = gh("api", "--allow-escape-sequences", path)
    except subprocess.CalledProcessError:
        log = gh("api", path)
    return ESCAPES.sub("", log)


def open_heads(repository):
    if not repository:
        return None
    try:
        return [{"label": pr["number"], "sha": pr["headRefOid"]}
                for pr in json.loads(gh("pr", "list", "-R", repository, "--state", "open", "--limit", "500", "--json", "number,headRefOid"))]
    except READ_ERRORS:
        return None


def git(root, *args):
    result = subprocess.run(["git", "-C", str(root), *args], capture_output=True, text=True, errors="replace", timeout=600)
    return result.stdout if result.returncode == 0 else None


def counted_file(path):
    return path.suffix in SOURCE_SUFFIXES and path.parts[:1] == ("core",) and "tests" not in path.parts


def changed_files(root, base, head):
    listing = git(root, "diff", "--name-status", "--no-renames", base, head)
    if listing is None:
        return None
    entries = [line.split("\t", 1) for line in listing.splitlines()]
    entries = [(status, name) for status, name in entries if counted_file(Path(name))]
    if entries:
        git(root, "diff", "--no-renames", "--output=" + os.devnull, base, head, "--", *[name for _, name in entries])
    files = {}
    for status, name in entries:
        before = "" if status == "A" else git(root, "show", base + ":" + name)
        after = "" if status == "D" else git(root, "show", head + ":" + name)
        if before is None or after is None:
            return None
        files[Path(name)] = (before, after)
    return files


def pending_changes(root, heads, remote="origin"):
    if heads is None:
        return None, []
    if heads:
        git(root, "fetch", "--quiet", "--no-tags", "--filter=blob:none", remote, *[head["sha"] for head in heads])
    fetched = git(root, "fetch", "--quiet", "--no-tags", "--filter=blob:none", remote, "main") if heads else None
    main = (git(root, "rev-parse", "FETCH_HEAD") if fetched is not None else None) or "HEAD"
    changes, unread = [], []
    for head in heads:
        base = git(root, "merge-base", main.strip(), head["sha"])
        files = changed_files(root, base.strip(), head["sha"]) if base else None
        if files is None:
            unread.append(head["label"])
        else:
            changes.append({"label": head["label"], "sha": head["sha"], "files": files})
    return changes, unread


def highest(root, changes):
    def contains(other, change):
        return other["sha"] != change["sha"] and subprocess.run(["git", "-C", str(root), "merge-base", "--is-ancestor", change["sha"], other["sha"]], capture_output=True, timeout=60).returncode == 0
    return [change for change in changes or [] if not any(contains(other, change) for other in changes if other is not change and other.get("sha") and change.get("sha"))]


def waiting_units(root, changes, select, measure):
    removed, added = {}, 0
    for path in sorted({path for change in changes or [] for path in change["files"] if select(path)}):
        found = [(measure(path, before) - measure(path, after), change["label"]) for change in changes for before, after in [change["files"].get(path, ("", ""))]]
        current = root / path
        units = min(max(units for units, _ in found), measure(path, read(current)) if current.is_file() else 0)
        added += max(0, -min(units for units, _ in found))
        if units > 0:
            removed[path] = (units, sorted({label for each, label in found if each > 0}))
    total = max(0, sum(units for units, _ in removed.values()) - added)
    return (removed if total else {}), total


def labels_text(labels):
    return " ".join("#" + str(label) for label in sorted(set(labels)))


def waiting_fields(removed, total):
    return {"waiting": total, "waiting_from": labels_text([label for _, labels in removed.values() for label in labels])}


def mark_waiting(row, units, left, labels, unit):
    if units > 0:
        row["prs"] = sorted(set(row["prs"]) | set(labels))
        row["detail"] += "; open pull requests remove " + str(units) + " " + unit
        row["state"] = "waiting" if units >= left else "progress"
    return row


def latest_steps(repository, count=5):
    if not repository:
        return None
    try:
        merged = json.loads(gh("pr", "list", "-R", repository, "--state", "merged", "--limit", "50", "--json", "number,title,mergedAt"))
        return sorted(merged, key=lambda pr: pr["mergedAt"], reverse=True)[:count]
    except READ_ERRORS:
        return None


def ctest_summaries(log):
    summaries = []
    for line in log.splitlines():
        match = CTEST_SUMMARY.search(line)
        if match:
            failed, total = int(match.group(1) or 0), int(match.group(2))
            summaries.append({"ran": total, "failed": failed, "skipped": 0})
        elif summaries and NOT_RUN.match(line):
            summaries[-1]["skipped"] += 1
    return summaries


def full_test_run(repository):
    if not repository:
        return None, "this build did not read the fork's CI runs"
    try:
        runs = []
        for event in ("schedule", "workflow_dispatch"):
            runs += json.loads(gh("run", "list", "-R", repository, "--workflow", WORKFLOW.name, "--branch", "main", "--event", event,
                                  "--limit", "10", "--json", "databaseId,headSha,url,createdAt"))
        for run in sorted(runs, key=lambda run: run["createdAt"], reverse=True):
            for job in json.loads(gh("run", "view", str(run["databaseId"]), "-R", repository, "--json", "jobs"))["jobs"]:
                if job["name"] != ARM64_JOB or job["conclusion"] not in ("success", "failure"):
                    continue
                log = job_log(repository, job["databaseId"])
                summaries = ctest_summaries(log)
                if len(summaries) in (2, 3):
                    registered = registered_tests(log)
                    return {"ordinary": summaries[0], "gpu": summaries[1], "window": summaries[2] if len(summaries) == 3 else None,
                            "registered": split_window_tests(registered) if len(summaries) == 3 else registered, "commit": run["headSha"], "date": run["createdAt"][:10]}, None
        return None, "no daily or manual run of main has finished every native test yet; a push to main only builds"
    except READ_ERRORS:
        return None, "the fork's CI runs could not be read"


def known_failures(text):
    lines = [line.split(None, 2) for line in text.splitlines() if line.strip() and not line.startswith("#")]
    return [{"platforms": set(fields[0].split(",")), "pattern": re.compile(fields[1]), "hangs": len(fields) > 2 and fields[2].startswith("Can hang")} for fields in lines if len(fields) > 1]


def count_tests(listing, known, is_gpu, is_window):
    names = {match.group(1) for match in map(LISTED_TEST.match, listing.splitlines()) if match}
    counts = {}
    for kind in ("ordinary", "gpu"):
        lines = [line for line in known if line["platforms"] & ({"all", "macos", "arm64", "metal"} if kind == "gpu" else {"all", "macos", "arm64"})]
        found = counts[kind] = dict.fromkeys(("registered", "known", "hangs", "window"), 0)
        for name in names:
            if bool(is_gpu.search(name)) != (kind == "gpu"):
                continue
            found["registered"] += 1
            matching = [line for line in lines if line["pattern"].fullmatch(name)]
            if any(line["hangs"] for line in matching):
                found["hangs"] += 1
            elif matching:
                found["known"] += 1
            elif is_window.search(name):
                found["window"] += 1
    return counts


def counts_line(counts):
    def part(label, found):
        return label + " " + str(found["registered"]) + " (known failures " + str(found["known"]) + ", could hang " + str(found["hangs"]) + ", window " + str(found["window"]) + ")"
    return "Registered tests: " + part("ordinary", counts["ordinary"]) + ", " + part("GPU", counts["gpu"])


def split_window_tests(registered):
    if registered is None:
        return None
    window = sum(found["window"] for found in registered.values())
    split = {kind: dict(found, registered=found["registered"] - found["window"], window=0) for kind, found in registered.items()}
    return dict(split, window={"registered": window, "known": 0, "hangs": 0, "window": 0})


def registered_tests(log):
    found = REGISTERED.findall(log)
    if not found:
        return None
    numbers = list(map(int, found[-1]))
    names = ("registered", "known", "hangs", "window")
    return {"ordinary": dict(zip(names, numbers[:4])), "gpu": dict(zip(names, numbers[4:]))}


TEST_KINDS = {"ordinary": ("ordinary", "tests that need no GPU"), "gpu": ("GPU", "GPU tests"), "window": ("on-screen windows", "tests that open a window, apart from known failures")}


def native_tests(run, problem, kind):
    label, tests = TEST_KINDS[kind]
    area = {
        "title": "Native tests: " + label,
        "means": "Of all registered " + tests + ", the share that passes in the native arm64 build. It does not say how many games run; a test left out or skipped counts as not passed.",
        "command": "ctest's summary and the line \"Registered tests:\" in the log of main's last daily or manual \"" + ARM64_JOB + "\" job, which counts ctest's full list before anything is left out",
        "note": "", "converted": 0, "total": None, "unit": "tests passing", "rows": [], "problem": problem,
    }
    if not run:
        return area
    counts = run[kind]
    if counts is None:
        return dict(area, problem="main's last full run did not run these tests")
    passed = counts["ran"] - counts["failed"] - counts["skipped"]
    source = "in the full run of " + run["date"] + " on " + run["commit"][:11]
    area["rows"] = [{"name": "Passed", "state": "direct", "detail": str(passed) + " " + source, "prs": []},
                    {"name": "Failed", "state": "original", "detail": str(counts["failed"]) + " " + source, "prs": []},
                    {"name": "Skipped by the test itself", "state": "original", "detail": str(counts["skipped"]) + " " + source, "prs": []}]
    area["note"] = str(passed) + " pass, " + str(counts["failed"]) + " fail and " + str(counts["skipped"]) + " skip themselves " + source + "."
    if not run["registered"]:
        area["problem"] = str(passed) + " tests pass " + source + ", but that run did not print how many tests there are, so there is no share"
        return area
    found = run["registered"][kind]
    left_out = found["known"] + found["hangs"] + found["window"]
    if counts["ran"] + left_out != found["registered"]:
        area["problem"] = str(passed) + " tests pass " + source + ", but its counts do not add up to all tests, so there is no share"
        return area
    area["rows"] += [{"name": "Known failures, left out", "state": "original", "detail": str(found["known"]) + " tests", "prs": []},
                     {"name": "Not run: could hang the GPU", "state": "original", "detail": str(found["hangs"]) + " tests", "prs": []},
                     {"name": "Not run: on-screen window tests", "state": "original", "detail": str(found["window"]) + " tests", "prs": []}]
    area["note"] += " Left out: " + str(found["known"]) + " known failures and " + str(found["hangs"] + found["window"]) + " tests that were not run."
    return dict(area, converted=passed, total=found["registered"], problem=None)


def workflow_value(root, name):
    path = root / WORKFLOW
    match = re.search(r"^\s*" + re.escape(name) + r":\s*(.+)$", read(path), re.MULTILINE) if path.is_file() else None
    return match.group(1).strip().strip("'\"") if match else None


def native(root):
    workflow = root / WORKFLOW
    builds = workflow.is_file() and "name: " + ARM64_JOB in read(workflow)
    libraries = library_names(root)
    return {
        "title": "Libraries built for arm64",
        "means": "Every system library compiles and links as native arm64 code. It says nothing about whether a library is complete or correct: see the native tests below.",
        "command": "ls core/libs/prx/*/CMakeLists.txt   # the \"" + ARM64_JOB + "\" job builds them all, and main is merged only when it passes",
        "note": str(len(libraries)) + " libraries, all built by CI for each merge." if builds else "",
        "converted": len(libraries) if builds else 0, "total": len(libraries) if builds and libraries else None, "unit": "libraries built",
        "problem": None if builds and libraries else "the CI job that builds the libraries for arm64 was not found",
        "rows": [{"name": name, "state": "direct", "detail": "built for arm64 in CI", "prs": []} for name in libraries] if builds else [],
    }


def translator_changed(root, commit):
    return git(root, "diff", "--quiet", commit, "HEAD", "--", TRANSLATOR) is None


def translator_run(root, repository):
    if not repository:
        return None, "this build did not read the fork's CI runs"
    try:
        runs = json.loads(gh("api", "repos/" + repository + "/actions/workflows/" + FEX_WORKFLOW + "/runs?branch=main&per_page=50"))["workflow_runs"]
        for run in runs:
            if run["event"] not in ("push", "workflow_dispatch", "schedule") or run["conclusion"] not in ("success", "failure"):
                continue
            for job in json.loads(gh("api", "repos/" + repository + "/actions/runs/" + str(run["id"]) + "/jobs"))["jobs"]:
                if job["name"] == FEX_JOB:
                    log = job_log(repository, job["id"])
                    fex, fixtures = FEX_SUMMARY.findall(log), FIXTURE_SUMMARY.findall(log)
                    if fex:
                        if translator_changed(root, run["head_sha"]):
                            return None, "the translator has changed since main's last finished run, on " + run["head_sha"][:11]
                        return {"fex": tuple(map(int, fex[-1])), "fixtures": tuple(map(int, fixtures[-1])) if fixtures else None, "commit": run["head_sha"][:11]}, None
        return None, "no run of the translator tests on main has finished yet"
    except READ_ERRORS:
        return None, "the fork's CI runs could not be read"


def translator(run, problem):
    fex = {
        "title": "Translator: FEX instruction tests",
        "means": "Of FEX's x86 instruction tests, the share that gives the right result after translation to arm64. It covers single instructions, not whole games.",
        "command": "the line \"FEX asm: <passed>/<run>\" in the log of the last finished \"" + FEX_JOB + "\" job on main",
        "note": "", "converted": 0, "total": None, "unit": "tests passing", "rows": [], "problem": problem,
    }
    fixtures = {
        "title": "Translator: native programs",
        "means": "Of the small PS5 test programs, the share that translates, runs natively and prints the right result.",
        "command": "the line \"Native fixtures: <passed>/<run>\" in the same log",
        "note": "", "converted": 0, "total": None, "unit": "programs passing", "rows": [],
        "problem": problem or "main's translator job does not run these programs yet",
    }
    if run:
        passed, total = run["fex"]
        fex.update(note="Main's run for " + run["commit"] + ".", converted=passed, total=total or None, problem=None if total else "the run counted no test")
        if run["fixtures"]:
            passed, total = run["fixtures"]
            fixtures.update(note="Main's run for " + run["commit"] + ".", converted=passed, total=total or None, problem=None if total else "the run counted no program")
    return [fex, fixtures]


def vulkan_calls(path, text):
    return len(VULKAN_CALL.findall(LINE_COMMENT.sub("", text)))


def graphics_file(path):
    return within(path, AGC)


def graphics(root, changes=None):
    removed, waiting = waiting_units(root, changes, graphics_file, vulkan_calls)
    rows, left, native_form, metal = [], 0, 0, 0
    paths = sources(root, AGC)
    for path in paths:
        relative, text = path.relative_to(root), read(path)
        calls = vulkan_calls(relative, text)
        direct = 0 if path.name.startswith("Metal") else len(METAL_CALL.findall(text))
        left, metal, native_form = left + calls, metal + direct, native_form + len(NATIVE_VULKAN_CALL.findall(text))
        if calls:
            units, labels = removed.get(relative, (0, []))
            rows.append(mark_waiting({"name": str(relative), "state": "original", "detail": str(calls) + " Vulkan calls" + (", " + str(direct) + " direct Metal calls" if direct else ""), "prs": []}, units, calls, labels, "Vulkan calls"))
        elif direct:
            rows.append({"name": str(relative), "state": "direct", "detail": str(direct) + " direct Metal calls", "prs": []})
    start = GRAPHICS_START["calls"]
    return {
        "title": "Graphics: Vulkan calls removed",
        "means": "Of the Vulkan calls the graphics driver made when the direct Metal work began, the share that is gone. It reaches 100% only when no Vulkan call is left. It does not measure speed or how many games draw correctly.",
        "command": "places in core/libs/prx/libSceAgcDriver (tests excluded, Metal files included) that look up a Vulkan function by name or call one; start: " + str(start) + " on " + GRAPHICS_START["commit"] + " (" + GRAPHICS_START["date"] + ")",
        "note": str(left) + " Vulkan calls are left; there were " + str(start) + " at the start. " + str(native_form) + " of those already reach the in-tree Metal code without the Vulkan dispatch, but still in Vulkan's form, so they count as left. For information: " + str(metal) + " direct Metal calls outside the Metal files.",
        "converted": max(0, start - left), "total": max(start, left) if paths else None, "unit": "Vulkan calls removed", "rows": rows,
        "problem": None if paths else "the graphics driver's sources were not found", "uses_open_work": True,
        **waiting_fields(removed, waiting),
    }


def operation_list(path=OPERATIONS):
    lines = read(path).splitlines() if path.is_file() else []
    facts = dict(line[2:].split(" ", 1) for line in lines if line.startswith("# "))
    return facts.get("commit"), {line for line in lines if line and not line.startswith("#")}


def msl_operations(texts):
    return {name for text in texts for labels in MSL_CASES.findall(text) for name in OPCODE.findall(labels)}


def refusal_reasons(text):
    reasons = set()
    for match in REFUSAL.finditer(text):
        end, depth, quoted = match.end(), 1, False
        while depth and end < len(text):
            letter = text[end]
            if quoted:
                end += letter == "\\"
                quoted = letter != '"'
            elif letter == '"':
                quoted = True
            else:
                depth += (letter == "(") - (letter == ")")
            end += 1
        reasons.add(" ".join(text[match.end():end - 1].split()))
    return reasons


def shaders(root, changes=None, listed=None):
    commit, names = listed or operation_list()
    sources_found = sources(root, RECOMPILER / "MslBackend")
    texts = [read(p) for p in sources_found]
    msl = msl_operations(texts)
    refusals = sorted(set().union(*map(refusal_reasons, texts)))
    pending = {}
    for change in changes or []:
        for path, (before, after) in change["files"].items():
            if within(path, RECOMPILER / "MslBackend"):
                for name in (msl_operations([after]) - msl_operations([before]) - msl) & names:
                    pending.setdefault(name, []).append(change["label"])
    rows = [{"name": name, "state": "direct" if name in msl else "waiting" if name in pending else "original",
             "detail": "written in MSL" if name in msl else "written in MSL by an open pull request" if name in pending else "SPIR-V only", "prs": sorted(set(pending.get(name, [])))} for name in sorted(names)]
    later = sorted(msl - names)
    return {
        "title": "Shaders: operations with an MSL version",
        "means": "Of the shader operations the SPIR-V route could write at commit " + str(commit) + ", the share the direct route to Metal's shading language (MSL) has a version of. The list stays as it was at that commit, also when the SPIR-V route is gone. It is not the share of game shaders: rare operations count as much as common ones, and a version can still refuse some inputs.",
        "command": "operations (IrOpcode) handled in core/shader/recompiler/MslBackend, out of those listed in tools/fork_progress_operations.txt; operations SPIR-V only refused are not listed",
        "note": str(len(names & msl)) + " of " + str(len(names)) + " operations." + (" Added after that commit and not in this figure: " + str(len(later)) + "." if later else "")
                + (" " + str(len(refusals)) + " kinds of refusal are left in the Metal writer, most of them rare; those that no passing test or game reaches become clear errors when SPIR-V goes." if refusals else ""),
        "converted": len(names & msl), "total": len(names) or None, "unit": "operations", "rows": rows, "later": later, "refusals": refusals,
        "problem": "the list of operations was not found" if not names else None if sources_found else "the MSL route's source was not found", "uses_open_work": True,
        "waiting": len(pending), "waiting_from": labels_text([label for labels in pending.values() for label in labels]),
    }


def shader_default(root):
    area = {
        "title": "Shaders: compute, vertex and pixel on Metal by default",
        "means": "Which route compute, vertex and pixel shaders take when nothing is set. Other kinds, such as tessellation, are not counted here, and a shader the MSL route cannot write yet still goes through SPIR-V.",
        "command": "the default of APS5_SHADER_BACKEND in VulkanDevice.cpp and the stages Recompiler.cpp gives to the MSL route",
        "note": "", "converted": 0, "total": None, "unit": "shader kinds on MSL by default", "rows": [], "problem": None,
    }
    device, recompiler = root / AGC / "Execution/src/VulkanDevice.cpp", root / RECOMPILER / "Recompiler.cpp"
    stages = MSL_STAGES.findall(read(recompiler)) if recompiler.is_file() else []
    switch = MSL_SWITCH.search(read(device)) if device.is_file() else None
    if switch is None or not stages:
        return dict(area, problem="the code that chooses the route has changed, so this figure needs a new rule")
    chosen = re.findall(r"ShaderStage::(\w+)", " ".join(stages))
    direct = switch.group(1) == "msl"
    kinds = (("Compute", "Compute"), ("Vertex", "Vertex"), ("Pixel", "Fragment"))
    area["rows"] = [{"name": name, "state": "direct" if direct and stage in chosen else "original",
                     "detail": "SPIR-V by default" if stage not in chosen else "MSL by default; SPIR-V with APS5_SHADER_BACKEND=spirv" if direct else "SPIR-V by default; MSL with APS5_SHADER_BACKEND=msl",
                     "prs": []} for name, stage in kinds]
    return dict(area, total=len(kinds), converted=sum(row["state"] == "direct" for row in area["rows"]))


def conditioned_lines(text):
    counts = dict.fromkeys(PLATFORMS, 0)
    stack = []
    for line in text.splitlines():
        match = CONDITION.match(line)
        if match:
            keyword, rest = match.groups()
            named = {name for name, pattern in PLATFORMS.items() if pattern.search(rest)}
            negated = keyword == "ifndef" or re.match(r"\s*!", rest) is not None
            if keyword in ("if", "ifdef", "ifndef"):
                stack.append((set() if negated else named, named if negated else set()))
            elif keyword == "elif" and stack:
                stack[-1] = (named, set())
            elif keyword == "else" and stack:
                stack[-1] = (stack[-1][1], set())
            elif keyword == "endif" and stack:
                stack.pop()
            continue
        for name in set().union(*(active for active, _ in stack)) if stack else ():
            counts[name] += 1
    return counts


def platform_group(path):
    parts = path.parts
    return Path(*parts[:4]) if parts[:3] == ("core", "libs", "prx") else Path(*parts[:2])


def legacy_lines(path, text):
    counts = conditioned_lines(text)
    return counts["linux"] + counts["x86_64"]


def platform(root, changes=None):
    removed, waiting = waiting_units(root, changes, counted_file, legacy_lines)
    totals, groups = dict.fromkeys(PLATFORMS, 0), {}
    paths = sources(root, Path("core"))
    for path in paths:
        group = groups.setdefault(platform_group(path.relative_to(root)), dict.fromkeys(PLATFORMS, 0))
        for name, value in conditioned_lines(read(path)).items():
            totals[name] += value
            group[name] += value
    rows = [{"name": "Windows code", "state": "original" if totals["windows"] else "removed", "detail": str(totals["windows"]) + " lines left; not part of the share", "prs": []}]
    for group, counts in sorted(groups.items()):
        lines = counts["linux"] + counts["x86_64"]
        if lines:
            inside = [entry for path, entry in removed.items() if platform_group(path) == group]
            rows.append(mark_waiting({"name": str(group), "state": "original", "detail": str(counts["linux"]) + " Linux lines, " + str(counts["x86_64"]) + " x86-64 lines", "prs": []},
                                     sum(units for units, _ in inside), lines, [label for _, labels in inside for label in labels], "Linux and x86-64 lines"))
    left, start = totals["linux"] + totals["x86_64"], PLATFORM_START["linux"] + PLATFORM_START["x86_64"]
    return {
        "title": "Platform: Linux and x86-64 code removed",
        "means": "Of the lines only Linux or x86-64 used when the fork began removing other platforms, the share that is gone. New arm64 code does not raise it.",
        "command": "lines inside #if blocks naming __linux__ or __x86_64__ under core/, tests excluded; start: " + str(PLATFORM_START["linux"]) + " Linux and " + str(PLATFORM_START["x86_64"]) + " x86-64 lines on " + PLATFORM_START["commit"] + " (" + PLATFORM_START["date"] + ")",
        "note": str(totals["linux"]) + " Linux lines and " + str(totals["x86_64"]) + " x86-64 lines are left; Windows lines, not part of the share: " + str(totals["windows"]) + ". For information: " + str(totals["arm64"]) + " lines are for arm64 only.",
        "converted": max(0, start - left), "total": max(start, left) if paths else None, "unit": "lines removed", "rows": rows,
        "problem": None if paths else "the engine's sources were not found", "uses_open_work": True,
        **waiting_fields(removed, waiting),
    }


REPOSITORY = "https://github.com/hedibravofox/AnyPS5-ARM-native"
STYLE = """
:root { --fg:#1f2328; --bg:#ffffff; --muted:#59636e; --line:#d1d9e0; --original:#b35900; --direct:#0a7d55; --progress:#1f6feb; --waiting:#8250df; --removed:#6e7781; }
@media (prefers-color-scheme: dark) { :root { --fg:#e6edf3; --bg:#0d1117; --muted:#9198a1; --line:#3d444d; --original:#f0a95a; --direct:#3fc28f; --progress:#6cb6ff; --waiting:#c297ff; --removed:#9198a1; } }
body { font: 15px/1.5 -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; color:var(--fg); background:var(--bg); max-width:760px; margin:0 auto; padding:24px 16px; }
h1, h2 { margin:1.2em 0 .4em; } h3 { margin:1.2em 0 0; } h3 + p { margin:0 0 .4em; } p, li { color:var(--fg); } .muted { color:var(--muted); }
code { font-size:12px; word-break:break-all; }
.state { font-weight:600; white-space:nowrap; } .s-original { color:var(--original); } .s-direct { color:var(--direct); } .s-progress { color:var(--progress); } .s-waiting { color:var(--waiting); } .s-removed { color:var(--removed); text-decoration:line-through; }
.bar { display:flex; height:18px; border:1px solid var(--line); border-radius:4px; overflow:hidden; margin:4px 0 2px; }
.bar span { display:block; height:100%; } .b-direct { background:var(--direct); } .b-waiting { background:var(--waiting); } .b-original { background:repeating-linear-gradient(45deg, var(--original) 0 6px, transparent 6px 9px); }
a { color:inherit; }
.missing { border:1px dashed var(--line); padding:4px 8px; border-radius:4px; }
dt { font-weight:600; margin-top:12px; } dd { margin:0; font-size:13px; }
details { margin:6px 0 18px; }
"""


def state_cell(state):
    label, symbol = STATES[state]
    return '<span class="state s-' + state + '">' + symbol + " " + escape(label) + "</span>"


def percent(value):
    if 0 < value < 0.001:
        return "under 0.1%"
    return "{:.1%}".format(min(value, 0.999) if value < 1 else 1)


def share_lines(area):
    title = "<strong>" + escape(area["title"]) + "</strong> "
    if area.get("problem") or not area["total"]:
        return ["<div><p class=\"missing\">" + title + "not available: " + escape(area.get("problem") or "nothing to count") + ".</p></div>"]
    share = area["converted"] / area["total"]
    waiting = min(area.get("waiting", 0), area["total"] - area["converted"])
    waiting_share = waiting / area["total"]
    text = title + percent(share) + ' <span class="muted">(' + str(area["converted"]) + " of " + str(area["total"]) + " " + escape(area["unit"]) + " on main)</span>"
    if waiting:
        text += " " + state_cell("waiting") + " +" + percent(waiting_share) + ' <span class="muted">(' + str(waiting) + ", " + escape(area["waiting_from"]) + ")</span>"
    label = area["title"] + " " + percent(share) + (", " + percent(waiting_share) + " waiting to merge" if waiting else "")
    bar = "".join('<span class="b-' + state + '" style="width:' + "{:.2f}".format(width * 100) + '%"></span>' for state, width in (("direct", share), ("waiting", waiting_share), ("original", 1 - share - waiting_share)) if width > 0)
    return ["<div>" + text, '<div class="bar" role="img" aria-label="' + escape(label) + '">' + bar + "</div></div>"]


def open_work_text(changes, unread):
    if changes is None:
        return "The open pull requests could not be read, so what waits to merge is missing here."
    return "Could not be read, so missing here: " + labels_text(unread) + "." if unread else ""


STEPS = (
    ("1. Remove SPIR-V", "Goal: no shader goes through SPIR-V, and its code and libraries are gone.", "Shaders"),
    ("2. Direct Metal", "Goal: the graphics driver calls Metal itself, without the Vulkan calls in between.", "Graphics"),
    ("3. The app on this engine", "Goal: the launcher takes a game from install to play as a native app, without Rosetta. There is no figure for this step.", None),
    ("4. Remove Linux and Windows code", "Goal: only code the Mac uses is left.", "Platform"),
    ("5. Performance", "Waits for the steps before it. There is no figure for this step.", None),
)


def render(areas, steps=None, changes=None, unread=()):
    out = ["<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">",
           "<title>Fork progress</title><style>" + STYLE + "</style></head><body>",
           "<h1>Fork progress</h1>",
           "<p>PS5 games as native Mac programs, with as few layers as possible in between. The engine and the translated games run as arm64 code, without Rosetta or MoltenVK. Five steps are ahead, in this order; the <a href=\"" + REPOSITORY + "/blob/main/docs/ROADMAP.md\">roadmap</a> lists what each one contains.</p>"]
    out.append("<h2>The path</h2>")
    placed = []
    for heading, text, prefix in STEPS:
        out.append("<h3>" + escape(heading) + '</h3><p class="muted">' + escape(text) + "</p>")
        for area in areas:
            if prefix and area["title"].startswith(prefix):
                placed.append(area)
                out += share_lines(area)
    rest = [area for area in areas if area not in placed]
    if rest:
        out.append("<h2>The base: native arm64</h2>")
        for area in rest:
            out += share_lines(area)
    text = open_work_text(changes, unread)
    if text:
        out.append('<p class="missing">' + escape(text) + "</p>")
    out.append("<details><summary>What each figure means</summary><p>The figures measure different things, so there is no total.</p><dl>")
    for area in areas:
        out.append("<dt>" + escape(area["title"]) + "</dt><dd>" + escape(area["means"]) + (" " + escape(area["note"]) if area["note"] else "")
                   + '<br><span class="muted">Counted by: <code>' + escape(area["command"]) + "</code></span></dd>")
    out.append('</dl><p>Every counted item: <a href="fork-progress.json">fork-progress.json</a>.</p></details>')
    out.append("<h2>Latest steps</h2>")
    if steps is None:
        out.append('<p class="missing">Not available: the merged pull requests could not be read.</p>')
    else:
        out.append("<ul>")
        out += ["<li>" + escape(pr["mergedAt"][:10]) + ' &nbsp; <a href="' + REPOSITORY + "/pull/" + str(pr["number"]) + '">#' + str(pr["number"]) + "</a> " + escape(pr["title"]) + "</li>" for pr in steps]
        out.append("</ul>")
    out.append('<p>The translator is checked with the excellent x86 instruction tests of <a href="https://github.com/FEX-Emu/FEX">FEX</a>. Thank you to its team.</p>')
    out.append('<p class="muted"><a href="' + REPOSITORY + '">Project</a> &nbsp; <a href="' + REPOSITORY + '/blob/main/docs/user/COMPATIBILITY.md">Tested games</a> &nbsp; <a href="progress.html">Library and shader details</a></p></body></html>')
    return "\n".join(out)


def measure(root, changes=None, tests=(None, "this build did not read the fork's CI runs"), translated=(None, "this build did not read the fork's CI runs")):
    top = highest(root, changes)
    return [native(root), *[native_tests(*tests, kind) for kind in TEST_KINDS], *translator(*translated), graphics(root, top), shaders(root, top), shader_default(root), platform(root, top)]


def main(argv=None):
    parser = argparse.ArgumentParser(description="Count this fork's progress toward native arm64 code, direct Metal and no code for other platforms.")
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--open-prs-of", metavar="OWNER/REPO", help="read the fork's open and merged pull requests and main's CI runs (uses gh and git)")
    parser.add_argument("--remote", default="origin", help="git remote to fetch the open pull requests' heads from")
    parser.add_argument("--count-tests", action="store_true", help="read `ctest -N` from standard input and print how many tests are registered and left out")
    args = parser.parse_args(argv)
    if args.count_tests:
        patterns = [re.compile(workflow_value(args.root, name)) for name in ("GPU_TESTS", "WINDOW_TESTS")]
        print(counts_line(count_tests(sys.stdin.read(), known_failures(read(args.root / KNOWN_FAILURES)), *patterns)))
        return 0
    if args.output is None:
        parser.error("an output directory is required")
    changes, unread = pending_changes(args.root, open_heads(args.open_prs_of), args.remote)
    steps = latest_steps(args.open_prs_of)
    areas = measure(args.root, changes, full_test_run(args.open_prs_of), translator_run(args.root, args.open_prs_of))
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "fork-progress.html").write_text(render(areas, steps, changes, unread), encoding="utf-8")
    (args.output / "fork-progress.json").write_text(json.dumps({"areas": areas, "latest_steps": steps, "open_pull_requests_read": changes is not None, "unread_pull_requests": unread}, indent=1, sort_keys=True), encoding="utf-8")
    for area in areas:
        if area.get("problem") or not area["total"]:
            print(area["title"] + ": not available: " + (area.get("problem") or "nothing to count"))
        else:
            print(area["title"] + ": " + str(area["converted"]) + "/" + str(area["total"]) + " (" + percent(area["converted"] / area["total"]) + ")" + (", " + str(area["waiting"]) + " waiting to merge" if area.get("waiting") else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
