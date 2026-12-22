#!/bin/sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
translator=${1:?build-translator directory}
out=${2:?output directory}
source=${3:-extra_smoke.c}
mkdir -p "$out/libs"
flags="-O1 -mavx2 -mfma -mbmi -mbmi2 -mlzcnt -mpopcnt -madx -mcx16"
python3 - "$here" "$root" "$out" "$source" "$flags" <<'PY'
import sys
here, root, out, source, flags = sys.argv[1:6]
sys.path.insert(0, f"{root}/core/relinker/relinker/tests/macos")
import guesttools
guesttools.compile(f"{here}/{source}", f"{out}/smoke.o", extra=["-x", "c", *flags.split()])
names = guesttools.symbols(f"{out}/smoke.o", "-u")
guesttools.nidify(f"{out}/smoke.o", f"{out}/smoke.nid.o")
guesttools.stub_library(names, f"{out}/libc.stub.prx", "libc.prx")
guesttools.link_executable([f"{out}/smoke.nid.o"], [f"{out}/libc.stub.prx"], f"{out}/eboot.elf")
PY
"$(brew --prefix llvm)/bin/clang" -arch x86_64 $flags -DHOST_REFERENCE "$here/$source" "$here/host_libc.c" -o "$out/smoke.rosetta"
clang -arch arm64 -O2 -dynamiclib -install_name @rpath/libc.prx "$here/host_libc.c" -o "$out/libs/libc.prx"
"$translator/aps5-translator" "$out/eboot.elf" "$out/smoke.o.arm64"
clang++ -arch arm64 "$out/smoke.o.arm64" "$translator/libaps5-translator-runtime.a" "$out/libs/libc.prx" -Wl,-rpath,@executable_path/libs -o "$out/smoke.translated"
"$out/smoke.rosetta" 2> "$out/rosetta.txt" > /dev/null
"$out/smoke.translated" 2> "$out/translated.txt" > /dev/null || true
diff "$out/rosetta.txt" "$out/translated.txt" && echo "extra smoke: identical to Rosetta"
