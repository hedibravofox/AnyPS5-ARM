import re
import sys

mode = sys.argv[1]
source = open(sys.argv[2]).read()
scalar = r"(i8|i16|i32|i64|ptr|float|double)"
load = re.compile(r"^(\s*%[\w.]+ = )load " + scalar + r", ptr (%[\w.]+)(.*)$")
store = re.compile(r"^(\s*)store " + scalar + r" ([^,]+), ptr (%[\w.]+)(.*)$")
vector_load = re.compile(r"^\s*%[\w.]+ = load <")
vector_store = re.compile(r"^(\s*)store <")
alignment = re.compile(r", align (\d+)")
load_order = {"rcpc": "acquire", "rcpc_novec": "acquire", "lda": "seq_cst", "loads_only": "acquire"}
store_order = {"rcpc": "release", "rcpc_novec": "release", "lda": "release", "stores_only": "release"}
fenced_vectors = mode in ("rcpc", "lda", "fence")
counts = {"load": 0, "store": 0, "vector_load": 0, "vector_store": 0}
output = []
for line in source.splitlines():
    if "volatile" in line or "atomic" in line:
        output.append(line)
        continue
    m = load.match(line)
    if m:
        counts["load"] += 1
        if mode in load_order:
            line = f"{m.group(1)}load atomic {m.group(2)}, ptr {m.group(3)} {load_order[mode]}{m.group(4)}"
            output.append(line)
        else:
            output.append(line)
            if mode == "fence":
                output.append("  fence acquire")
        continue
    m = store.match(line)
    if m:
        counts["store"] += 1
        if mode in store_order:
            output.append(f"{m.group(1)}store atomic {m.group(2)} {m.group(3)}, ptr {m.group(4)} {store_order[mode]}{m.group(5)}")
        else:
            if mode == "fence":
                output.append("  fence release")
            output.append(line)
        continue
    if vector_load.match(line):
        counts["vector_load"] += 1
        output.append(line)
        if fenced_vectors:
            output.append("  fence acquire")
        continue
    if vector_store.match(line):
        counts["vector_store"] += 1
        if fenced_vectors:
            output.append("  fence release")
        output.append(line)
        continue
    output.append(line)
open(sys.argv[3], "w").write("\n".join(output) + "\n")
print(mode, counts, file=sys.stderr)
