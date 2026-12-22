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
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc", ".inl", ".m", ".mm", ".S", ".s"}
STATES = {
    "original": ("Original engine", "\u25cb"),
    "direct": ("Direct engine", "\u2714"),
    "progress": ("In progress", "\u25d0"),
    "waiting": ("Done, waiting to merge", "\u25d1"),
    "removed": ("Removed", "\u2715"),
}
VULKAN_CALL = re.compile(r"\bPFN_vk[A-Z][A-Za-z0-9]*")
METAL_CALL = re.compile(r"\bMTL[A-Z][A-Za-z0-9]*")
CONDITION = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")
PLATFORMS = {
    "linux": re.compile(r"__linux__|\bLINUX\b"),
    "x86_64": re.compile(r"__x86_64__|_M_X64|__i386__"),
    "windows": re.compile(r"\b_WIN32\b|\b_WIN64\b|_MSC_VER"),
    "arm64": re.compile(r"__aarch64__|__arm64__|_M_ARM64"),
}


def sources(root, directory):
    base = root / directory
    if not base.is_dir():
        return []
    return sorted(p for p in base.rglob("*") if p.is_file() and p.suffix in SOURCE_SUFFIXES and "tests" not in p.relative_to(root).parts)


def read(path):
    return path.read_text(encoding="utf-8", errors="replace")


def line_count(paths):
    return sum(read(p).count("\n") for p in paths)


def workflow_targets(text, name):
    match = re.search(r"^\s*" + re.escape(name) + r":\s*(.+)$", text, re.MULTILINE)
    return match.group(1).strip().strip("'\"").split() if match else []


def workflow_list(root, name):
    path = root / WORKFLOW
    return workflow_targets(read(path), name) if path.is_file() else []


def library_names(root):
    base = root / LIBRARIES
    return {p.name for p in base.iterdir() if (p / "CMakeLists.txt").is_file()} if base.is_dir() else set()


def builds_everything_natively(text):
    return "name: " + ARM64_JOB in text and not workflow_targets(text, "ARM64_TARGETS")


def arm64_targets(text, libraries):
    return set(libraries) if builds_everything_natively(text) else set(workflow_targets(text, "ARM64_TARGETS"))


PORT_LABEL = "arm64-port:"
NATIVE_BRANCH = "native-arm64"
ARM64_JOB = "Engine (macOS arm64, native)"
CTEST_SUMMARY = re.compile(r"(\d+)% tests passed(?:, (\d+) tests? failed)? out of (\d+)")


def gh(*args):
    return subprocess.run(["gh", *args], capture_output=True, text=True, check=True, timeout=60).stdout


def open_heads(repository):
    if not repository:
        return None
    try:
        heads = [{"label": pr["number"], "sha": pr["headRefOid"], "labels": [label["name"] for label in pr.get("labels", [])]}
                 for pr in json.loads(gh("pr", "list", "-R", repository, "--state", "open", "--limit", "500", "--json", "number,headRefOid,labels"))]
        branch = gh("api", "repos/" + repository + "/branches/" + NATIVE_BRANCH, "--jq", ".commit.sha").strip()
        if branch:
            heads.append({"label": NATIVE_BRANCH, "sha": branch, "labels": []})
        return heads
    except (OSError, subprocess.SubprocessError, ValueError, KeyError):
        return None


def port_labels(heads):
    if heads is None:
        return None
    targets = {}
    for head in heads:
        for name in head["labels"]:
            if name.startswith(PORT_LABEL) and isinstance(head["label"], int):
                targets.setdefault(name[len(PORT_LABEL):], []).append(head["label"])
    return targets


def git(root, *args):
    result = subprocess.run(["git", "-C", str(root), *args], capture_output=True, text=True, timeout=600)
    return result.stdout if result.returncode == 0 else None


def counted_file(path):
    parts = path.parts
    return path.suffix in SOURCE_SUFFIXES and parts[:1] == ("core",) and "tests" not in parts


def pending_changes(root, heads, remote="origin"):
    if heads is None:
        return None
    shas = [head["sha"] for head in heads]
    if shas:
        git(root, "fetch", "--quiet", "--no-tags", "--filter=blob:none", remote, *shas)
    changes = []
    for head in heads:
        base = git(root, "merge-base", "HEAD", head["sha"])
        if not base:
            continue
        base = base.strip()
        listing = git(root, "diff", "--name-only", "--no-renames", base, head["sha"]) or ""
        names = [name for name in listing.splitlines() if counted_file(Path(name))]
        if names:
            git(root, "diff", "--no-renames", "--output=" + os.devnull, base, head["sha"], "--", *names)
        files = {}
        for name in names:
            path = Path(name)
            if counted_file(path):
                files[path] = (git(root, "show", base + ":" + name) or "", git(root, "show", head["sha"] + ":" + name) or "")
        libraries = library_names(root)
        added = arm64_targets(git(root, "show", head["sha"] + ":" + WORKFLOW.as_posix()) or "", libraries)
        added -= arm64_targets(git(root, "show", base + ":" + WORKFLOW.as_posix()) or "", libraries)
        changes.append({"label": head["label"], "sha": head["sha"], "targets": added, "files": files})
    return changes


def lowest(root, changes):
    lowest_changes = []
    for change in changes:
        below = [other for other in changes if other is not change and other.get("sha") and change.get("sha") and other["sha"] != change["sha"]
                 and subprocess.run(["git", "-C", str(root), "merge-base", "--is-ancestor", other["sha"], change["sha"]], capture_output=True, timeout=60).returncode == 0]
        if not below:
            lowest_changes.append(change)
    return lowest_changes


def waiting_units(root, changes, select, measure):
    by_file = {}
    for change in changes or []:
        for path, (before, after) in change["files"].items():
            if not select(path):
                continue
            removed = measure(path, before) - measure(path, after)
            if removed <= 0:
                continue
            current = root / path
            left = measure(path, read(current)) if current.is_file() else 0
            removed = min(removed, left)
            if removed <= 0:
                continue
            units, found = by_file.get(path, (0, []))
            by_file[path] = (max(units, removed), found + [change])
    return {path: (units, [change["label"] for change in lowest(root, found)]) for path, (units, found) in by_file.items()}


def labels_text(labels):
    return " ".join("#" + str(label) if isinstance(label, int) else str(label) for label in sorted(set(labels), key=lambda label: (isinstance(label, str), str(label).zfill(8))))


def waiting_fields(by_file):
    labels = [label for _, names in by_file.values() for label in names]
    return {"waiting": sum(units for units, _ in by_file.values()), "waiting_from": labels_text(labels)}


def mark_waiting(row, units, left, labels, unit):
    if units <= 0:
        return row
    row["prs"] = sorted(set(row["prs"]) | set(labels), key=lambda label: (isinstance(label, str), str(label).zfill(8)))
    row["detail"] += "; open work removes " + str(units) + " " + unit
    if units >= left:
        row["state"] = "waiting"
    return row


def latest_steps(repository, count=10):
    if not repository:
        return None
    try:
        merged = json.loads(gh("pr", "list", "-R", repository, "--state", "merged", "--limit", "50", "--json", "number,title,mergedAt"))
        return sorted(merged, key=lambda pr: pr["mergedAt"], reverse=True)[:count]
    except (OSError, subprocess.SubprocessError, ValueError, KeyError):
        return None


def ctest_summary(log):
    matches = CTEST_SUMMARY.findall(log)
    if not matches:
        return None
    failed = sum(int(match[1] or 0) for match in matches)
    total = sum(int(match[2]) for match in matches)
    return {"passed": total - failed, "total": total}


def arm64_test_run(repository):
    if not repository:
        return None
    try:
        runs = []
        for event in ("schedule", "workflow_dispatch"):
            runs += json.loads(gh("run", "list", "-R", repository, "--workflow", WORKFLOW.name, "--branch", "main", "--event", event,
                                  "--limit", "10", "--json", "databaseId,headSha,url,createdAt"))
        for run in sorted(runs, key=lambda run: run["createdAt"], reverse=True):
            jobs = json.loads(gh("run", "view", str(run["databaseId"]), "-R", repository, "--json", "jobs"))["jobs"]
            for job in jobs:
                if job["name"] == ARM64_JOB and job["conclusion"] == "success":
                    summary = ctest_summary(gh("api", "repos/" + repository + "/actions/jobs/" + str(job["databaseId"]) + "/logs"))
                    if summary:
                        return dict(summary, commit=run["headSha"][:11], url=run["url"])
        return None
    except (OSError, subprocess.SubprocessError, ValueError, KeyError):
        return None


def native(root, prs, changes=None):
    workflow = root / WORKFLOW
    text = read(workflow) if workflow.is_file() else ""
    everything = builds_everything_natively(text)
    targets = arm64_targets(text, library_names(root))
    tests = workflow_list(root, "ARM64_TESTS")
    found = {}
    for change in changes or []:
        for target in change["targets"] - targets:
            found.setdefault(target, []).append(change)
    added = {target: [change["label"] for change in lowest(root, found_changes)] for target, found_changes in found.items()}
    rows = []
    base = root / LIBRARIES
    for library in sorted(p for p in base.iterdir() if (p / "CMakeLists.txt").is_file()) if base.is_dir() else []:
        done = [] if library.name in targets else added.get(library.name, [])
        numbers = [] if library.name in targets or done else sorted(set((prs or {}).get(library.name, [])))
        if library.name in targets:
            state, detail, labels = "direct", "built and tested for arm64 in CI", []
        elif done:
            state, detail, labels = "waiting", "x86-64 under Rosetta on main; open work adds it to the arm64 build", sorted(set(done), key=lambda label: (isinstance(label, str), str(label).zfill(8)))
        elif numbers:
            state, detail, labels = "progress", "x86-64 under Rosetta; an open pull request ports it", numbers
        else:
            state, detail, labels = "original", "x86-64 under Rosetta", []
        rows.append({"name": library.name, "state": state, "detail": detail, "prs": labels})
    converted = sum(r["state"] == "direct" for r in rows)
    waiting = [r for r in rows if r["state"] == "waiting"]
    return {
        "title": "Native arm64",
        "what": "Host libraries that build and run as native arm64 code, without Rosetta.",
        "command": "ls core/libs/prx/*/CMakeLists.txt   # the \"" + ARM64_JOB + "\" job in .github/workflows/anytogether-ci.yml builds every library" if everything else "grep -E '^ *ARM64_TARGETS:' .github/workflows/anytogether-ci.yml   # a library is converted when its target is in this list; libraries: core/libs/prx/*/CMakeLists.txt",
        "note": "Main is merged only when CI is green, and CI builds every library for arm64. The tests that fail there are the arm64 lines of .github/anytogether-ci/ctest-known-failures.txt." if everything else "Main is merged only when CI is green, so a library in the list builds and passes its arm64 tests. Arm64 test pattern: " + (" ".join(tests) if tests else "none yet") + ".",
        "converted": converted, "total": len(rows), "unit": "libraries", "rows": rows,
        "waiting": len(waiting), "waiting_from": labels_text([label for r in waiting for label in r["prs"]]),
    }


FEX_WORKFLOW = "Translator tests"
FEX_JOB = "Translator (macOS arm64, FEX instruction tests)"
FEX_BRANCH = "native-arm64"
FEX_SUMMARY = re.compile(r"FEX asm: (\d+)/(\d+)")


def fex_summary(log):
    matches = FEX_SUMMARY.findall(log)
    if not matches:
        return None
    passed, run = matches[-1]
    return {"passed": int(passed), "run": int(run)}


def fex_run(repository):
    if not repository:
        return None
    try:
        runs = json.loads(gh("api", "repos/" + repository + "/actions/runs?branch=" + FEX_BRANCH + "&event=push&status=success&per_page=50"))["workflow_runs"]
        for run in runs:
            if run["name"] != FEX_WORKFLOW:
                continue
            jobs = json.loads(gh("api", "repos/" + repository + "/actions/runs/" + str(run["id"]) + "/jobs"))["jobs"]
            for job in jobs:
                if job["name"] == FEX_JOB and job["conclusion"] == "success":
                    summary = fex_summary(gh("api", "repos/" + repository + "/actions/jobs/" + str(job["id"]) + "/logs"))
                    if summary:
                        return dict(summary, commit=run["head_sha"][:11])
        return None
    except (OSError, subprocess.SubprocessError, ValueError, KeyError):
        return None


def translator(fex):
    if fex:
        rows = [{"name": "FEX x86 instruction tests", "state": "direct", "detail": str(fex["passed"]) + " of " + str(fex["run"]) + " passed in " + FEX_BRANCH + "'s CI run for " + fex["commit"], "prs": []}]
        note = str(fex["passed"]) + " of " + str(fex["run"]) + " FEX instruction tests pass through the translator."
    else:
        rows = [{"name": "FEX x86 instruction tests", "state": "original", "detail": "not yet in CI", "prs": []}]
        note = "Not yet in CI: no successful run of the FEX job on " + FEX_BRANCH + "."
    return {
        "title": "Translator: FEX tests",
        "what": "FEX's x86 instruction tests run through the ahead-of-time translator to arm64.",
        "command": "the line \"FEX asm: <passed>/<run>\" in the log of the last successful \"" + FEX_JOB + "\" job on " + FEX_BRANCH,
        "note": note,
        "converted": fex["passed"] if fex else 0, "total": fex["run"] if fex else None, "unit": "tests passing",
        "state": "direct" if fex else "original", "rows": rows,
    }


def tools(root, tests):
    libraries = library_names(root)
    rows = [{"name": target, "state": "direct", "detail": "built for arm64 in CI", "prs": []}
            for target in workflow_list(root, "ARM64_TARGETS") if target not in libraries]
    pattern = workflow_list(root, "ARM64_TESTS")
    if tests:
        rows.append({"name": " ".join(pattern) or "Tests on arm64", "state": "direct",
                     "detail": str(tests["passed"]) + " of " + str(tests["total"]) + " tests passed on arm64 in main's CI run for " + tests["commit"], "prs": []})
    return {
        "title": "Tools and tests on arm64",
        "what": "Build tools and test programs that CI builds and runs as native arm64 code; the step before the libraries.",
        "command": "ARM64_TARGETS in .github/workflows/anytogether-ci.yml that are not libraries; the test count adds ctest's summary lines in the log of main's last successful \"" + ARM64_JOB + "\" job",
        "note": (str(len(rows) - (1 if tests else 0)) + " targets build for arm64" + (", and " + str(tests["passed"]) + " tests pass there." if tests else "; no test count, since this build could not read main's CI runs.")),
        "converted": len(rows), "total": None, "unit": "targets and test runs", "rows": rows,
    }


def vulkan_calls(path, text):
    return len(VULKAN_CALL.findall(text))


def graphics_file(path):
    return path.parts[:len(AGC.parts)] == AGC.parts and not path.name.startswith("Metal")


def graphics(root, prs, changes=None):
    waiting = waiting_units(root, changes, graphics_file, vulkan_calls)
    rows = []
    vulkan_sites = 0
    direct_sites = 0
    layer_lines = 0
    for path in sources(root, AGC):
        relative = path.relative_to(root)
        text = read(path)
        if path.name.startswith("Metal"):
            layer_lines += text.count("\n")
            rows.append({"name": str(relative), "state": "original", "detail": "Vulkan-on-Metal layer, " + str(text.count("\n")) + " lines", "prs": []})
            continue
        vulkan = len(VULKAN_CALL.findall(text))
        metal = len(METAL_CALL.findall(text))
        vulkan_sites += vulkan
        direct_sites += metal
        if vulkan:
            units, labels = waiting.get(relative, (0, []))
            rows.append(mark_waiting({"name": str(relative), "state": "original", "detail": str(vulkan) + " Vulkan calls", "prs": []}, units, vulkan, labels, "Vulkan calls"))
        elif metal:
            rows.append({"name": str(relative), "state": "direct", "detail": str(metal) + " direct Metal calls", "prs": []})
    moltenvk = any("moltenvk" in read(p).lower() for p in [root / "CMakeLists.txt", *sorted((root / "cmake").glob("*.cmake"))] if p.is_file())
    rows.insert(0, {"name": "MoltenVK in the build", "state": "original" if moltenvk else "removed", "detail": "referenced by the CMake files" if moltenvk else "no CMake file references it", "prs": []})
    return {
        "title": "Graphics",
        "what": "Graphics driver code that calls Vulkan, against driver code that calls Metal directly.",
        "command": "git grep -c 'PFN_vk[A-Z]' -- core/libs/prx/libSceAgcDriver ':!*tests*' ':!*/Metal*'   # Vulkan calls; direct: MTL* outside the Metal* layer files",
        "note": str(vulkan_sites) + " Vulkan calls and " + str(direct_sites) + " direct Metal calls in the driver; the Vulkan-on-Metal layer has " + str(layer_lines) + " lines.",
        "converted": direct_sites, "total": direct_sites + vulkan_sites, "unit": "call sites", "rows": rows,
        **waiting_fields(waiting),
    }


def spirv_file(path):
    parts = path.parts
    return parts[:len(RECOMPILER.parts)] == RECOMPILER.parts and len(parts) > len(RECOMPILER.parts) + 1 \
        and parts[len(RECOMPILER.parts)].endswith("Backend") and "spirv" in parts[len(RECOMPILER.parts)].lower()


def lines_of(path, text):
    return text.count("\n")


def shaders(root, prs, changes=None):
    waiting = waiting_units(root, changes, spirv_file, lines_of)
    rows = []
    base = root / RECOMPILER
    backends = sorted(p for p in base.iterdir() if p.is_dir() and p.name.endswith("Backend")) if base.is_dir() else []
    converted = total = 0
    for backend in backends:
        lines = line_count(sources(root, backend.relative_to(root)))
        direct = "spirv" not in backend.name.lower()
        row = {"name": str(backend.relative_to(root)), "state": "direct" if direct else "original", "detail": str(lines) + " lines, " + ("to Metal's shading language" if direct else "to SPIR-V, then SPIRV-Cross to Metal's shading language"), "prs": []}
        if not direct:
            inside = [(units, labels) for path, (units, labels) in waiting.items() if path.parts[:len(backend.relative_to(root).parts)] == backend.relative_to(root).parts]
            row = mark_waiting(row, sum(units for units, _ in inside), lines, [label for _, labels in inside for label in labels], "lines")
        rows.append(row)
        total += lines
        converted += lines if direct else 0
    return {
        "title": "Shaders",
        "what": "The shader recompiler's backends: the SPIR-V route against a direct route to Metal's shading language.",
        "command": "find core/shader/recompiler -maxdepth 1 -type d -name '*Backend' | xargs -I{} sh -c 'find {} -type f | xargs cat | wc -l'",
        "note": "In use today: " + ("the direct Metal route" if converted and converted == total else "the SPIR-V route") + ".",
        "converted": converted, "total": total, "unit": "backend lines", "rows": rows,
        **waiting_fields(waiting),
    }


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


def legacy_lines(path, text):
    counts = conditioned_lines(text)
    return counts["linux"] + counts["x86_64"]


def platform_group(path):
    parts = path.parts
    return Path(*parts[:4]) if parts[:3] == ("core", "libs", "prx") else Path(*parts[:2])


def platform(root, prs, changes=None):
    waiting = waiting_units(root, changes, counted_file, legacy_lines)
    rows = []
    totals = dict.fromkeys(PLATFORMS, 0)
    groups = {}
    for path in sources(root, Path("core")):
        counts = conditioned_lines(read(path))
        parts = path.relative_to(root).parts
        group = platform_group(path.relative_to(root))
        for name, value in counts.items():
            totals[name] += value
            groups.setdefault(group, dict.fromkeys(PLATFORMS, 0))[name] += value
    for group, counts in sorted(groups.items()):
        legacy = counts["linux"] + counts["x86_64"]
        if legacy:
            inside = [(units, labels) for path, (units, labels) in waiting.items() if platform_group(path) == group]
            rows.append(mark_waiting({"name": str(group), "state": "original", "detail": str(counts["linux"]) + " Linux lines, " + str(counts["x86_64"]) + " x86-64 lines", "prs": []},
                                     sum(units for units, _ in inside), legacy, [label for _, labels in inside for label in labels], "Linux and x86-64 lines"))
    rows.insert(0, {"name": "Windows code", "state": "removed" if totals["windows"] == 0 else "original", "detail": str(totals["windows"]) + " lines under Windows conditions", "prs": []})
    legacy = totals["linux"] + totals["x86_64"]
    return {
        "title": "Platform",
        "what": "Code kept only for Linux or x86-64, which goes when the fork is macOS on Apple silicon only.",
        "command": "lines inside #if/#ifdef blocks naming __linux__ or __x86_64__ (and _WIN32, __aarch64__) under core/, tests excluded",
        "note": str(totals["linux"]) + " Linux lines and " + str(totals["x86_64"]) + " x86-64 lines remain; " + str(totals["arm64"]) + " lines are arm64-only.",
        "converted": totals["arm64"], "total": totals["arm64"] + legacy, "unit": "platform lines", "rows": rows,
        **waiting_fields(waiting),
    }


STYLE = """
:root { --fg:#1f2328; --bg:#ffffff; --muted:#59636e; --line:#d1d9e0; --original:#b35900; --direct:#0a7d55; --progress:#1f6feb; --waiting:#8250df; --removed:#6e7781; }
@media (prefers-color-scheme: dark) { :root { --fg:#e6edf3; --bg:#0d1117; --muted:#9198a1; --line:#3d444d; --original:#f0a95a; --direct:#3fc28f; --progress:#6cb6ff; --waiting:#c297ff; --removed:#9198a1; } }
body { font: 15px/1.5 -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; color:var(--fg); background:var(--bg); max-width:980px; margin:0 auto; padding:24px 16px; }
h1, h2 { margin:1.2em 0 .4em; } p, li { color:var(--fg); } .muted { color:var(--muted); }
code { font-size:12px; word-break:break-all; }
.legend { display:flex; flex-wrap:wrap; gap:8px 20px; padding:8px 12px; border:1px solid var(--line); border-radius:6px; }
.state { font-weight:600; white-space:nowrap; } .s-original { color:var(--original); } .s-direct { color:var(--direct); } .s-progress { color:var(--progress); } .s-waiting { color:var(--waiting); } .s-removed { color:var(--removed); text-decoration:line-through; }
.bar { display:flex; height:18px; border:1px solid var(--line); border-radius:4px; overflow:hidden; margin:4px 0 2px; }
.bar span { display:block; height:100%; } .b-direct { background:var(--direct); } .b-waiting { background:var(--waiting); } .b-original { background:repeating-linear-gradient(45deg, var(--original) 0 6px, transparent 6px 9px); }
table { border-collapse:collapse; width:100%; font-size:13px; } th, td { text-align:left; padding:4px 8px; border-bottom:1px solid var(--line); vertical-align:top; }
details { margin:6px 0 18px; }
"""


def state_cell(state):
    label, symbol = STATES[state]
    return '<span class="state s-' + state + '">' + symbol + " " + escape(label) + "</span>"


def render(areas, prs_known, steps=None, waiting_known=None):
    waiting_known = prs_known if waiting_known is None else waiting_known
    out = ["<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">",
           "<title>Fork progress: from the original engine to the direct engine</title><style>" + STYLE + "</style></head><body>",
           "<h1>Fork progress</h1>",
           "<p>This fork's goal is to translate PS5 games to the Mac as directly as possible, with the fewest layers in between. "
           "Every figure on this page is counted from the source tree by <code>tools/fork_progress.py</code>; the rule behind each is shown with it.</p>",
           '<div class="legend">' + "".join(state_cell(s) for s in STATES) + "</div>",
           '<p class="muted">' + escape(STATES["original"][0]) + ": the layered path of the original engine (x86-64 under Rosetta, Vulkan and MoltenVK, SPIR-V, Linux code). "
           + escape(STATES["direct"][0]) + ": native arm64, Metal directly, shaders to Metal's shading language. "
           + (escape(STATES["progress"][0]) + ": an open pull request on this fork carries the label arm64-port:<library>; graphics, shaders and platform have no in-progress state yet. " if prs_known else "In progress is not shown: this build had no list of open pull requests. ")
           + (escape(STATES["waiting"][0]) + ": an open pull request on this fork, or the " + NATIVE_BRANCH + " branch, already makes the change, counted against the tree it starts from and only where main does not have it yet. It is never counted as " + escape(STATES["direct"][0].lower()) + ": every percentage below is main's alone. " if waiting_known else escape(STATES["waiting"][0]) + " is not shown: this build could not read the open pull requests and the " + NATIVE_BRANCH + " branch. ")
           + escape(STATES["removed"][0]) + ": no longer in the tree.</p>",
           ]
    if steps:
        out.append("<h2>Latest steps</h2><p class=\"muted\">The last " + str(len(steps)) + " pull requests merged into this fork's main.</p><ul>")
        for pr in steps:
            out.append("<li>" + escape(pr["mergedAt"][:10]) + " &nbsp; #" + str(pr["number"]) + " " + escape(pr["title"]) + "</li>")
        out.append("</ul>")
    out.append("<h2>Converted share</h2>")
    for area in areas:
        if area["total"] is None:
            out.append("<div><strong>" + escape(area["title"]) + "</strong> " + state_cell(area.get("state", "direct")) + ' <span class="muted">(' + escape(area["note"]) + ")</span></div>")
            continue
        share = area["converted"] / area["total"] if area["total"] else 0.0
        waiting = min(area.get("waiting", 0), area["total"] - area["converted"]) if area["total"] else 0
        waiting_share = waiting / area["total"] if area["total"] else 0.0
        out.append("<div><strong>" + escape(area["title"]) + "</strong> " + "{:.1%}".format(share) + ' <span class="muted">(' + str(area["converted"]) + " of " + str(area["total"]) + " " + escape(area["unit"]) + " " + escape(STATES["direct"][0].lower()) + " on main)</span>"
                   + (" " + state_cell("waiting") + " +" + "{:.1%}".format(waiting_share) + ' <span class="muted">(' + str(waiting) + " " + escape(area["unit"]) + ", " + escape(area.get("waiting_from", "")) + ")</span>" if waiting else ""))
        out.append('<div class="bar" role="img" aria-label="' + escape(area["title"]) + " {:.1%} converted".format(share) + (", {:.1%} waiting to merge".format(waiting_share) if waiting else "") + '"><span class="b-direct" style="width:' + "{:.2f}".format(share * 100) + '%"></span>'
                   + ('<span class="b-waiting" style="width:' + "{:.2f}".format(waiting_share * 100) + '%"></span>' if waiting else "")
                   + '<span class="b-original" style="width:' + "{:.2f}".format(100 - share * 100 - waiting_share * 100) + '%"></span></div></div>')
    for area in areas:
        out.append("<h2>" + escape(area["title"]) + "</h2><p>" + escape(area["what"]) + " " + escape(area["note"]) + "</p>")
        out.append('<p class="muted">Counted by: <code>' + escape(area["command"]) + "</code></p>")
        counts = {s: sum(r["state"] == s for r in area["rows"]) for s in STATES}
        out.append("<p>" + " &nbsp; ".join(state_cell(s) + " " + str(counts[s]) for s in STATES if counts[s]) + "</p>")
        out.append("<details" + (" open" if len(area["rows"]) <= 40 else "") + "><summary>" + str(len(area["rows"])) + " rows</summary><table><tr><th>State</th><th>Item</th><th>Detail</th></tr>")
        for row in area["rows"]:
            prs = labels_text(row["prs"])
            out.append("<tr><td>" + state_cell(row["state"]) + "</td><td><code>" + escape(row["name"]) + "</code></td><td>" + escape(row["detail"]) + (" (" + prs + ")" if prs else "") + "</td></tr>")
        out.append("</table></details>")
    out.append('<p><a href="progress.html">Library and shader progress of the engine</a> (upstream\'s table).</p></body></html>')
    return "\n".join(out)


def measure(root, prs, tests=None, fex=None, changes=None):
    return [native(root, prs, changes), tools(root, tests), translator(fex), graphics(root, prs, changes), shaders(root, prs, changes), platform(root, prs, changes)]


def main(argv=None):
    parser = argparse.ArgumentParser(description="Count this fork's progress from the original engine to the direct engine.")
    parser.add_argument("output", type=Path)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--open-prs-of", metavar="OWNER/REPO", help="mark libraries labelled arm64-port:<library> as in progress, count what open pull requests and the " + NATIVE_BRANCH + " branch already do as waiting to merge, list the latest merged pull requests and read main's arm64 test count (uses gh and git)")
    parser.add_argument("--remote", default="origin", help="git remote to fetch the open pull requests' heads and the " + NATIVE_BRANCH + " branch from")
    args = parser.parse_args(argv)
    heads = open_heads(args.open_prs_of)
    prs = port_labels(heads)
    changes = pending_changes(args.root, heads, args.remote)
    steps = latest_steps(args.open_prs_of)
    areas = measure(args.root, prs, arm64_test_run(args.open_prs_of), fex_run(args.open_prs_of), changes)
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "fork-progress.html").write_text(render(areas, prs is not None, steps, changes is not None), encoding="utf-8")
    (args.output / "fork-progress.json").write_text(json.dumps({"areas": areas, "latest_steps": steps or []}, indent=1, sort_keys=True), encoding="utf-8")
    for area in areas:
        print(area["title"] + ": " + str(area["converted"]) + ("" if area["total"] is None else "/" + str(area["total"])) + " " + area["unit"] + " converted"
              + (", " + str(area["waiting"]) + " waiting to merge" if area.get("waiting") else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
