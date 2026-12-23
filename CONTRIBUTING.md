# Contributing

## Code

- Follow the [coding conventions](docs/dev/CONVENTIONS.md): naming, no comments except [technical debt](docs/dev/TechnicalDebt.md), Conventional Commits.
- Every `APS5_*` or `ANYPS5_*` name a pull request adds to the code has a row in [docs/dev/ENVIRONMENT.md](docs/dev/ENVIRONMENT.md). A row for a name the pull request stops reading is removed. `tools/check_conventions.py` reports a violation as `env-reference`.
- **Every exported PS5 function with `APS5_VABI` must have exactly one declaration in a header reachable through the library's `<library>.hpp`. Duplicate declarations in headers, `.cpp` files and tests are forbidden. This is checked by the Python test [`public_headers`](core/libs/tests/test_public_headers.py).**
- Every function either does exactly what it is supposed to or throws. Unimplemented exports call `NotImplemented_nid_no_patch(__func__)` (see [libSceAudioIn](core/libs/prx/libSceAudioIn/Export.cpp)). An input on which the console module itself faults or asserts calls `GuestFault_nid_no_patch(__func__)` instead; every use names that input in the pull request or in the library's [technical debt](docs/dev/TechnicalDebt.md).
- Pull requests that add or change shader instruction semantics say where they come from: measured on hardware (which GPU and what was checked, e.g. with the [hardware oracle](docs/dev/HW_ORACLE.md)) or the exact source (ISA section, LLVM, ACO or Mesa file). Reviewers check the semantics on hardware. Cases the source doesn't settle throw, and behaviour not verified on hardware is recorded in [technical debt](docs/dev/TechnicalDebt.md).
- An export's signature or behaviour taken from a title's call sites or from a library's disassembly follows [reading titles and libraries](docs/dev/REVERSE_ENGINEERING.md): a call site settles the arguments, not what the library does.
- A silent stub is allowed only when it unblocks a title and only affects the UI; add it under Silent stubs in its library's [technical debt](docs/dev/debt/) file.
- Missing imports fail at startup with a clear error; don't replace them with fallbacks that keep running.
- Implement the general behaviour of a function, not what one title happens to need.
- Don't add replacements for modules that titles ship themselves in `sce_module/`, `sce_modules/` or `prx/`: engine or middleware modules (Cohtml, FMOD, GOG Galaxy) and SDK libraries that only wrap other system libraries. The relinker converts and loads the title's own module, and a host library with the same name is left out of `DT_NEEDED`. Only system libraries, which reach the kernel or the hardware, are reimplemented in [core/libs/prx](core/libs/prx). A host copy may still exist for a wrapped library that some dumps lack entirely, like libSceNpCppWebApi: the title's own module wins whenever one is shipped, so it is only ever consulted by titles that ship nothing.
- Avoid non-standard extensions (`__attribute__`, etc.) where standard C++ is enough. Helper symbols that must not become NIDs use the `_nid_no_patch` or `_nid_no_patch_cut` suffix.
- `alignas` takes at most 8192; `tools/check_conventions.py` reports a larger one. A larger block is aligned at run time inside a bigger buffer.
- The relinker uses only the C++20 standard library.
- Third-party code is added as a submodule under `3rdparty/` and built from source, not found on the system. With `ANYPS5_USE_SYSTEM_DEPS=ON` some packages (SDL2, freetype, Vulkan-Headers, SPIRV-Headers, glslang and SPIRV-Tools, the last only with `ANYPS5_ENABLE_SPIRV_TOOLS=ON`) come from the system instead; that resolution lives in [cmake/SystemDeps.cmake](cmake/SystemDeps.cmake) and the default build never reads the system.
- Don't add tests that only check that a symbol is exported: a missing export already fails at startup.
- Each test finishes in 30 s on the CI runners, GPU tests included, counting the first run with no shader cache. ctest runs in parallel there, so a slow test competes for the cores and times out on some runs and not others. Split or shrink a test that gets close instead of raising its timeout. CI reports every test over 30 s as a warning on the pull request.

## Build and test

Toolchains are listed in the [build instructions](docs/dev/BUILD.md).

For relinker changes, use the [relinker-only build](docs/dev/BUILD.md#relinker-only) to build and test without third-party submodules, system libraries or a GPU; it adds `-DANYPS5_RELINKER_ONLY=ON` to the first command below. Changes to system libraries or shaders still need the full build and relevant runtime tests.

The full build needs the submodules (`git submodule update --init --recursive`):

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Python 3 is optional; without it some relinker tests are not registered.

[CI](.github/workflows/anytogether-ci.yml) builds the engine for macOS arm64 and tests it:

- **Pull request:** when it changes the engine or its build files, CI builds everything and runs the tests the change reaches, plus a fixed core set. A change to GPU code runs every GPU test. The GPU tests run in a step of their own on the Mac's Metal device. A pull request from another fork runs on GitHub's Macs.
- **Push to `main`:** CI builds everything and runs no tests.
- **Every night:** CI builds `main` and runs every test, and the tests that open a window.

`ci-ok` sums up these jobs. CI leaves out the tests listed in [ctest-known-failures.txt](.github/anytogether-ci/ctest-known-failures.txt), each with its reason. A change to the translator also runs the [translator tests](.github/workflows/translator-tests.yml). Every test runs up to three times until it passes.

A new pull request job needs a file filter: `paths` or `paths-ignore` on the `pull_request` trigger, or `needs: eligibility` with an `if` on one of its outputs. The Conventions check fails a workflow change that adds a job without one.

The Conventions check runs automatically for every contributor, including first-time contributors. It uses the checker from the current tip of the base branch, so rules added after a pull request was opened apply to its next run, and reads pull request Git objects without executing pull request code. The Conventions check runs on every pull request and fails when a rule on this page is broken. It accepts code comments only when the pull request also changes [technical debt](docs/dev/TechnicalDebt.md), the index or a file in `docs/dev/debt/`, and only UTF-8 text files. Run it locally before pushing; without `--base` it compares with `upstream/main`, then `origin/main`, then `main`. In a clone where another remote holds this fork's `main`, name it with `--base <remote>/main`:

```
python3 tools/check_conventions.py
```

To check the pull request title and description the same way before opening it, add `--title "<title>" --body <file>`, where the file holds the description written from the template. HTML comments in it, such as the hints of the template, are ignored.

## Branches and pull requests

The [pull request template](.github/pull_request_template.md) is the checklist for these rules.

- One branch per topic, based on current `main`. Follow-up work goes in a new pull request, not into an open one.
- Before starting, check that no open pull request already implements the same functions: `python3 tools/pr_overlap.py --names <function>...` checks exported PS5 functions and prints whether `main` implements each export or still stubs it and which open pull requests add it or edit its body. It does not check internal functions, shared helpers or instruction opcodes; inspect candidate pull requests directly for those changes. Run `python3 tools/pr_overlap.py --branch <branch>` before opening a pull request to check file and line overlaps.
- Technical debt entries are added, changed and removed through a fragment in `docs/dev/debt/changes/`, not by editing the debt files; the format is in [technical debt](docs/dev/TechnicalDebt.md#fragments).
- Keep the branch up to date with `main` and resolve conflicts yourself; rebasing and force-pushing is fine.
- An AGC test executable and its tests are registered in `core/libs/prx/libSceAgcDriver/tests/cmake/<executable>.cmake`; the tests of an execution test in `tests/execution/` go in the fragment of its `agc_driver_<name>_tests` executable. `CMakeLists.txt` includes the fragments in sorted order, and only when `BUILD_TESTING` is on, so a fragment uses nothing another fragment defines and needs no `BUILD_TESTING` guard of its own. A pull request whose change to `libSceAgcDriver/CMakeLists.txt` conflicts after the split rebases and runs `python3 tools/agc_test_split.py resolve` during the stopped rebase, which moves its registrations to their fragments and leaves conflict markers where `main` changed the same lines.
- A new libc or libkernel test executable and its tests are registered in `core/libs/prx/libc/tests/cmake/<executable>.cmake` or `core/libs/prx/libkernel/tests/cmake/<executable>.cmake`. That library's `CMakeLists.txt` includes the fragments in sorted order after its own registrations, so a fragment can use what `CMakeLists.txt` defines but nothing another fragment defines. Tests already registered in `CMakeLists.txt` stay there.
- If a pull request needs another one first, say so on the checklist line (`Depends on: #N`; `none` otherwise).
- If a pull request fixes a reported issue, write `Fixes #N` on its checklist line (`none` otherwise).
- If a pull request fixes a stop or a wrong result seen on a title, name the title ID on the checklist line (`Unblocks: PPSA01325`; `none` otherwise).
- For GPU changes, list the chip and macOS version of each Mac the GPU tests ran on, and their result, on the checklist line.
- Fixes a title needs go to `main` as pull requests.
- When `tools/pr_overlap.py` finds open pull requests that change the same lines or exports, agree with their authors which one goes first and declare it with `Depends on`.
- `tools/pr_overlap.py` reads the repository this one was forked from unless told otherwise, so add `--repo hedibravofox/AnyPS5-ARM-native`. It lists the open pull requests through the GitHub CLI, so `gh` must be on `PATH` and signed in (`gh auth login`) or given a `GH_TOKEN`. It merges them with `git merge-tree --write-tree`, which needs Git 2.38 or newer.
- Run the tests before opening the pull request and describe what was tested (OS, title or homebrew).
- A pull request that claims a change in speed shows the summary lines of `main` and of the change, from the same machine and scene, and attaches the traces, captured as [Performance trace](docs/dev/BUILD.md#performance-trace) describes. A `perf(tools)`, `perf(ci)` or `perf(build)` pull request has no title to capture, so it reports its own before and after timings.
- Changes to the AGC driver, the shader recompiler or VideoOut run the same focused tests on `main` and the change under Metal API validation, on the same Mac, with [`tools/metal_validation_gate.py`](docs/dev/BUILD.md#metal-api-validation). Confirm that the change adds no validation error compared with `main`, and name each GPU the GPU tests ran on (chip and macOS version) on the `GPUs tested` checklist line. CI runs the GPU tests without validation. Never run a test that `.github/anytogether-ci/ctest-known-failures.txt` lists for `metal`: some of them hang the GPU and restart the Mac.
- Investigation notes, reports, screenshots and logs go in the pull request, not in the repository. Images are not added to the repository.
- Say whether the change was written with AI assistance. The author of the pull request is responsible for every line of it.

## Documentation

Text in the repository is dry, strict and concise. Record known gaps, unknown NIDs and signatures in [technical debt](docs/dev/TechnicalDebt.md) instead of new files. An entry states the gap first (what differs from the console, what is unverified, what throws) and describes the implemented behaviour only as far as the gap needs it. A pull request that closes a gap removes its entry, or cuts it to what is still open, instead of rewriting it to describe the corrected behaviour. An entry goes in `docs/dev/debt/<name>.md`, named after the first `core/` path it links (`<name>` for `core/libs/prx/<name>/...`, otherwise for `core/<name>/...`), under the same `###` sections as the index; entries that link neither stay in the index. A pull request whose `TechnicalDebt.md` change conflicts after the split rebases and runs `python3 tools/debt_split.py resolve` during the stopped rebase, which moves its added, edited and removed entries to their files; `python3 tools/debt_split.py split` moves entries left in the index.

A link to a Markdown file with a `#fragment` must name a heading of that file, as GitHub writes its anchor: the text of the heading in lowercase, with punctuation removed and spaces turned into hyphens. The check reports a fragment that matches no heading (`doc-anchor`) in the lines a pull request adds; it does not check fragments that were already there. A debt entry (a `- ` line in a debt file or fragment) longer than 1000 characters is reported as a warning (`debt-length`): shorten it to the gap, what is unverified, and what throws.

## Maintainer scripts

- `python3 tools/rebase_verify.py <old> <new> [--onto BRANCH] [--repo REPO]` checks that a rebased branch kept its added and deleted lines, file modes, authors and commits. `--onto` names the branch the new commits sit on; by default it is `upstream/main`, then `origin/main`. In a clone where another remote holds this fork's `main`, name that one.
