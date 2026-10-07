#!/usr/bin/env python3
import pathlib
p = pathlib.Path("/mnt/d/x32/emulator/src/main.cpp")
t = p.read_text()
if "model/boot_config.h" not in t:
    t = t.replace('#include "model/board.h"', '#include "model/board.h"\n#include "model/boot_config.h"')
    print("main.cpp include added")
t = t.replace("    std::vector<std::string> qpaths;\n", "")
p.write_text(t)

p = pathlib.Path("/mnt/d/x32/emulator/CMakeLists.txt")
t = p.read_text()
if "boot_config.cpp" not in t:
    t = t.replace("  src/model/board.cpp", "  src/model/board.cpp\n  src/model/boot_config.cpp")
    p.write_text(t)
    print("CMakeLists updated")
print("done")
