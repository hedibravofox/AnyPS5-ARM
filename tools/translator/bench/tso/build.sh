#!/bin/sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?output directory}
clang=${CLANG:-$(brew --prefix llvm)/bin/clang}
cpu=${CPU:-apple-m4}
mkdir -p "$out"
"$clang" -O2 -mcpu=$cpu -S -emit-llvm "$here/kernels.c" -o "$out/kernels.ll"
"$clang" -O2 -mcpu=$cpu -c "$here/main.c" -o "$out/main.o"
for mode in ${MODES:-plain rcpc rcpc_novec lda fence loads_only stores_only}; do
    python3 "$here/order_ir.py" $mode "$out/kernels.ll" "$out/kernels.$mode.ll"
    "$clang" -O2 -mcpu=$cpu -c "$out/kernels.$mode.ll" -o "$out/kernels.$mode.o"
    "$clang" "$out/main.o" "$out/kernels.$mode.o" -o "$out/bench.$mode"
    objdump -d --no-show-raw-insn "$out/kernels.$mode.o" > "$out/kernels.$mode.s"
done
