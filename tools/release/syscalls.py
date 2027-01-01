#!/usr/bin/env python3
"""syscalls.py PROGRAM.elf RSF < names : system calls and services against app.rsf, and the deepest stack of each thread by direct calls."""
import re, subprocess, sys
sys.setrecursionlimit(20000)
elf, rsf = sys.argv[1:]
T = "/opt/devkitpro/devkitARM/bin/arm-none-eabi-"
run = lambda *a: subprocess.run(a, check=True, capture_output=True, text=True, errors="replace").stdout
d = run(T + "objdump", "-d", "--no-show-raw-insn", elf)
text = open(rsf).read()
allowed = {int(n): k for k, n in re.findall(r"^    (\w+): (\d+)$", text.split("SystemCallAccess:")[1].split("ServiceAccess")[0], re.M)}
services = set(re.findall(r"^    - (\S+)", text.split("ServiceAccessControl:")[1].split("SystemControlInfo")[0], re.M))
size, calls, indirect, svcs, f = {}, {}, set(), {}, None
num = lambda x: {"sl": 10, "fp": 11, "ip": 12, "sp": 13, "lr": 14, "pc": 15}.get(x) or int(x[1:] or 0)
for line in d.splitlines():
    m = re.match(r"^([0-9a-f]+) <(.+)>:$", line)
    if m:
        f = m[2]; size.setdefault(f, 0); calls.setdefault(f, set()); continue
    m = re.match(r"^\s*[0-9a-f]+:\s+(\S+)\s*(.*)", line)
    if not m or not f: continue
    op, arg = m[1], m[2]
    if re.match(r"(svc|swi)", op): svcs.setdefault(int(re.search(r"0x([0-9a-f]+)", arg)[1], 16), set()).add(f)
    if (op.startswith("push") or re.match(r"stmdb|stmfd", op) and arg.startswith("sp!")) and "{" in arg:
        for r in re.search(r"\{(.*)\}", arg)[1].split(","):
            a = r.strip().split("-"); size[f] += 4 * (num(a[1]) - num(a[0]) + 1 if len(a) == 2 else 1)
    elif op.startswith("vpush"):
        r = re.search(r"\{(.*)\}", arg)[1].split("-"); size[f] += (int(r[-1][1:]) - int(r[0][1:]) + 1) * (8 if r[0].startswith("d") else 4)
    elif re.match(r"subs?(\.w)?$|subw$", op) and re.match(r"sp, (sp, )?#", arg): size[f] += int(re.search(r"#(\d+)", arg)[1])
    elif op.startswith("str") and "[sp, #-" in arg and arg.endswith("!"): size[f] += int(re.search(r"#-(\d+)", arg)[1])
    m = re.search(r"<([^+>]+)>", arg)
    if op[0] == "b" and op[:3] not in ("bic", "bfi", "bfc") and m and m[1] != f: calls[f].add(m[1])
    if op.startswith("blx") and not m: indirect.add(f)
bad = {allowed.get(n, hex(n)): sorted(s) for n, s in svcs.items() if n not in allowed and n < 0x80}
print("system calls used: %d, not in app.rsf: %s" % (len(svcs), bad or "none"))
print("numbers above 0x7F (Luma or GBA):", {hex(n): sorted(s)[:4] for n, s in svcs.items() if n >= 0x80} or "none")
strings = set(run(T + "strings", "-n", "4", elf).splitlines())
names = {s for s in strings if re.match(r"^(\$?[a-zA-Z]{2,5}[:$][A-Za-z0-9:]{1,6}|APT:[AUS]|err:f|dsp::DSP|gsp::(Gpu|Lcd))$", s)}
print("service names in the program, not in app.rsf:", sorted(names - services)); print("in both:", sorted(services & strings))
memo = {}
def depth(f, path=()):
    if f in memo: return memo[f]
    if f in path: return 0, (f + " (recursion)",)
    best = (0, ())
    for g in calls.get(f, ()): best = max(best, depth(g, path + (f,)))
    memo[f] = size.get(f, 0) + best[0], (f,) + best[1]
    return memo[f]
for entry in sys.stdin.read().split():
    for f in [n for n in size if n == entry or n.startswith(entry + ".")]:
        n, path = depth(f); print("%6d bytes  %s: %s" % (n, f, " > ".join(path[:12])), "| pointers in:", sorted(set(path) & indirect))
