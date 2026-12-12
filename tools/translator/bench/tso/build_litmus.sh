#!/bin/sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
translator=${1:?build-translator directory}
out=${2:?output directory}
mkdir -p "$out/libs"
python3 - "$here" "$root" "$out" <<'PY'
import sys
here, root, out = sys.argv[1:4]
sys.path.insert(0, f"{root}/core/relinker/relinker/tests/macos")
import guesttools
guesttools.compile(f"{here}/litmus.c", f"{out}/litmus.o", extra=["-x", "c", "-O2"])
names = guesttools.symbols(f"{out}/litmus.o", "-u")
guesttools.nidify(f"{out}/litmus.o", f"{out}/litmus.nid.o")
guesttools.stub_library(names, f"{out}/libc.stub.prx", "libc.prx")
guesttools.link_executable([f"{out}/litmus.nid.o"], [f"{out}/libc.stub.prx"], f"{out}/eboot.elf")
PY
clang -arch arm64 -O2 -dynamiclib -install_name @rpath/libc.prx "$here/host_libc.c" -o "$out/libs/libc.prx"
"$(brew --prefix llvm)/bin/clang" -arch x86_64 -O2 -DHOST_REFERENCE "$here/litmus.c" "$here/host_libc.c" -o "$out/litmus.rosetta"
for mode in ${MODES:-none branch rcpc-scalar}; do
    APS5_TRANSLATOR_ORDERING=$mode "$translator/aps5-translator" "$out/eboot.elf" "$out/litmus.$mode.o"
    clang++ -arch arm64 "$out/litmus.$mode.o" "$translator/libaps5-translator-runtime.a" "$out/libs/libc.prx" -Wl,-rpath,@executable_path/libs -o "$out/litmus.$mode"
done
