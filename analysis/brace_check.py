import re

lines = open(r"D:\x32\emulator\src\dsp\sharc_core.cpp",
             encoding="utf-8").read().splitlines()
# find compute() start
start = None
for i, l in enumerate(lines):
    if "bool SharcCore::compute(" in l:
        start = i
        break
depth = 0
for i in range(start, len(lines)):
    l = lines[i]
    # strip line comments and strings crudely
    l = re.sub(r'//.*$', '', l)
    l = re.sub(r'"[^"]*"', '""', l)
    for ch in l:
        if ch == '{':
            depth += 1
        elif ch == '}':
            depth -= 1
            if depth == 0:
                print(f"compute() closes at line {i + 1}: {lines[i]!r}")
                break
    if depth == 0:
        break
# also print depth at specific lines
depth = 0
for i in range(start, len(lines)):
    l = re.sub(r'//.*$', '', lines[i])
    l = re.sub(r'"[^"]*"', '""', l)
    for ch in l:
        if ch == '{':
            depth += 1
        elif ch == '}':
            depth -= 1
    if i + 1 in (245, 380, 400, 420, 440, 450, 468, 470, 576, 579):
        print(f"line {i + 1}: depth {depth}")
