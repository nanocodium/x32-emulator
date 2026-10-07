from pathlib import Path
p = Path('/root/qemu/hw/arm/fsl-imx25.c')
s = p.read_text()
start = s.index('/* X32')
print(s[max(0,start-180):start+7000])
