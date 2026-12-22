#!/bin/sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
translator=${1:?build-translator directory}
out=${2:?output directory}
mkdir -p "$out"
python3 - "$here" "$root" "$out" <<'PY'
import sys
here, root, out = sys.argv[1:4]
sys.path.insert(0, f"{root}/core/relinker/relinker/tests/macos")
import guesttools
flags = ["-x", "c", "-O2", "-mavx2", "-mfma", "-mbmi", "-mbmi2", "-mlzcnt", "-mpopcnt"]
guesttools.compile(f"{here}/guest_bench.c", f"{out}/guest.o", extra=flags)
guesttools.compile(f"{here}/kernels.c", f"{out}/kernels.o", extra=flags)
defined = set(guesttools.symbols(f"{out}/kernels.o", "-g", "--defined-only"))
names = [n for n in guesttools.symbols(f"{out}/guest.o", "-u") if n not in defined]
guesttools.nidify(f"{out}/guest.o", f"{out}/guest.nid.o")
guesttools.nidify(f"{out}/kernels.o", f"{out}/kernels.nid.o")
guesttools.stub_library(names, f"{out}/libc.stub.prx", "libc.prx")
guesttools.link_executable([f"{out}/guest.nid.o", f"{out}/kernels.nid.o"], [f"{out}/libc.stub.prx"], f"{out}/eboot.elf")
PY
mkdir -p "$out/libs"
"$(brew --prefix llvm)/bin/clang" -arch x86_64 -O2 -mavx2 -mfma -mbmi -mbmi2 -mlzcnt -mpopcnt -DHOST_REFERENCE "$here/guest_bench.c" "$here/kernels.c" "$here/host_libc.c" -o "$out/bench.rosetta"
clang -arch arm64 -O2 -dynamiclib -install_name @rpath/libc.prx "$here/host_libc.c" -o "$out/libs/libc.prx"
for mode in ${MODES:-none rcpc rcpc-scalar}; do
    APS5_TRANSLATOR_ORDERING=$mode "$translator/aps5-translator" "$out/eboot.elf" "$out/guest.$mode.o"
    clang++ -arch arm64 "$out/guest.$mode.o" "$translator/libaps5-translator-runtime.a" "$out/libs/libc.prx" -Wl,-rpath,@executable_path/libs -o "$out/bench.translated.$mode"
done
