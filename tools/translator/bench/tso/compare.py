import collections
import math
import subprocess
import sys

rounds = int(sys.argv[1])
programs = dict(arg.split("=", 1) for arg in sys.argv[2:])
best = collections.defaultdict(lambda: float("inf"))
for _ in range(rounds):
    for name, path in programs.items():
        output = subprocess.run([path], capture_output=True, text=True, check=True).stdout
        for line in output.splitlines():
            kernel, value = line.split()
            best[name, kernel] = min(best[name, kernel], float(value))
names = list(programs)
kernels = sorted({kernel for _, kernel in best})
print("kernel".ljust(12) + "".join(name.rjust(14) for name in names))
for kernel in kernels:
    print(kernel.ljust(12) + "".join(f"{best[name, kernel]:14.2f}" for name in names))
reference = names[0]
print("geomean".ljust(12) + "".join(f"{math.exp(sum(math.log(best[name, k] / best[reference, k]) for k in kernels) / len(kernels)):13.2f}x" for name in names))
