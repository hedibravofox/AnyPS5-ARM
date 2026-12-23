"""Run the test scripts that need only the source tree and Python: no build, no submodules, no guest dump."""
import argparse
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIRECTORIES = ("tools", "core/libs/nid/tests")
NEED_A_BUILD = {
    "core/libs/nid/tests/test_dynamic_strings.py",
    "core/libs/nid/tests/test_patch_dependencies.py",
    "core/libs/nid/tests/test_pe_references.py",
    "tools/test_web.py",
}
SLOW = {"tools/tests/" + name + ".py" for name in (
    "test_check_compile", "test_check_compile_modes", "test_check_conventions_comments", "test_configure_seed", "test_performance_bisect",
    "test_pr_overlap", "test_pr_overlap_branch_scan", "test_rebase_verify", "test_select_tests", "test_shader_cache_runtime_sources",
    "test_test_registration", "test_trace_digest", "test_unwrap_self", "test_vulkan_validation_gate")}
CHECKS = (("tools/check_test_registration.py", "--scripts"), ("tools/guest_pointer_audit.py", "libSceVideoOut", "--require-zero"))


def scripts(root):
    listed = subprocess.run(["git", "-C", str(root), "ls-files", "--", *DIRECTORIES], capture_output=True, text=True, check=True).stdout.splitlines()
    return [name for name in listed if Path(name).name.startswith("test_") and name.endswith(".py")]


def commands(root, quick):
    return [*CHECKS, *((name,) for name in scripts(root) if name not in NEED_A_BUILD and not (quick and name in SLOW))]


def run(root, command, timeout):
    start = time.monotonic()
    try:
        done = subprocess.run([sys.executable, *command], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=timeout)
        passed, output = done.returncode == 0, done.stdout
    except subprocess.TimeoutExpired:
        passed, output = False, "still running after " + str(timeout) + " s"
    return command, passed, output, time.monotonic() - start


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--quick", action="store_true", help="leave out the slow scripts")
    parser.add_argument("--list", action="store_true", help="print the commands instead of running them")
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    parser.add_argument("--timeout", type=int, default=240, metavar="SECONDS")
    args = parser.parse_args(argv)
    chosen = commands(args.root, args.quick)
    if args.list:
        print("\n".join(" ".join(command) for command in chosen))
        return 0
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda command: run(args.root, command, args.timeout), chosen))
    failed = [result for result in results if not result[1]]
    for command, _, output, seconds in failed:
        print("FAILED " + " ".join(command) + " ({:.1f} s)".format(seconds))
        print(output[-6000:])
    for command, _, _, seconds in sorted(results, key=lambda result: -result[3])[:5]:
        print("{:6.1f} s  ".format(seconds) + " ".join(command))
    print("Source tests: " + str(len(results) - len(failed)) + "/" + str(len(results)) + " passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
