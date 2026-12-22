#!/bin/zsh
set -e
translator=${1:?build-translator directory}
elf=${2:?guest ELF}
out=${3:?output directory}
shards=${4:-12}
mkdir -p "$out"
start=$(date +%s)
/usr/bin/time -l "$translator/aps5-translator" "$elf" "$out/discovery.bin" --discover > "$out/discovery.log" 2>&1
pids=()
for k in $(seq 0 $((shards - 1))); do
    APS5_TRANSLATOR_DISCOVERY="$out/discovery.bin" APS5_TRANSLATOR_SHARD=$k/$shards /usr/bin/time -l "$translator/aps5-translator" "$elf" "$out/shard$k.o" > "$out/shard$k.log" 2>&1 &
    pids+=($!)
done
failed=0
for pid in $pids; do wait $pid || failed=1; done
echo "translated $elf in $(( $(date +%s) - start )) s with $shards shards"
grep -h "maximum resident" "$out"/shard*.log | awk '{if ($1 > peak) peak = $1} END {printf "peak shard memory %.1f GiB\n", peak / 2^30}'
llvm=$(brew --prefix llvm)/bin
"$llvm/llvm-nm" -u "$out"/shard*.o | grep -v ":$" | awk '{print $NF}' | sort -u > "$out/undefined.txt"
"$llvm/llvm-nm" --defined-only -g "$out"/shard*.o | grep -v ":$" | awk '{print $NF}' | sort -u > "$out/defined.txt"
comm -23 "$out/undefined.txt" "$out/defined.txt" | grep -E '^_[A-Za-z0-9+-]{11}$' > "$out/imports.txt" || true
echo "$(wc -l < "$out/imports.txt" | tr -d ' ') imported NIDs"
exit $failed
