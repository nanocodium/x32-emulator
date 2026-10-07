import subprocess
out = subprocess.run(
    ["wsl", "-u", "root", "-e", "/mnt/d/x32/emulator/build/x32emu", "dsp-run",
     "/mnt/d/x32/firmware/X32_Firmware_4.13.update", "--member",
     "binary/mixdsp_image_48k_2", "--entry", "0x90300", "--steps", "100000",
     "--trace"], capture_output=True, text=True).stdout.splitlines()
prev = []
for line in out:
    s = line.strip()
    if len(s) > 7 and s[6] == ":":
        try:
            pc = int(s[:6], 16)
        except ValueError:
            continue
        if not (0x90100 <= pc < 0x90891):
            print("left code at step", len(prev))
            for p in prev[-12:]:
                print("  ", p[:150])
            print(" ->", s[:150])
            break
        prev.append(s)
