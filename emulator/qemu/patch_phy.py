#!/usr/bin/env python3
"""Implement the LAN9118 vendor PHY registers the firmware touches.

QEMU upstream leaves registers 17 (Mode Control/Status), 18 (Special Modes),
27 (Special Control/Status Indications) and 31 (PHY Special Control/Status)
unimplemented.  The X32 firmware writes reg 18 during FEC init (visible as
"lan9118_phy_write: reg 18 not implemented" in the trace log) and reads the
link/speed status out of reg 31 on real LAN9118 silicon.

Semantics follow the LAN9118 datasheet DS00002266B, sections 5.5.8/5.5.9/
5.5.10/5.5.13.  Idempotent and consistent with the other patch_qemu.py-style
scripts (QEMU_DIR selects the tree, default /root/qemu for WSL).
"""
import os
import pathlib
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))


def replace(path, old, new):
    p = Q / path
    t = p.read_text()
    if new in t:
        print(f"  {path}: already patched")
        return
    if old not in t:
        print(f"FATAL: pattern not found in {path}")
        sys.exit(1)
    p.write_text(t.replace(old, new, 1))
    print(f"  {path}: patched")


# 1. state fields
replace("include/hw/net/lan9118_phy.h",
        """    uint16_t ints;
    uint16_t int_mask;
    qemu_irq irq;
""",
        """    uint16_t ints;
    uint16_t int_mask;
    /* X32: LAN9118 vendor registers (datasheet DS00002266B 5.5.8/9/10/13). */
    uint16_t mode_ctrl;       /* 17: EDPWRDOWN bit 13; ENERGYON bit 1 is RO. */
    uint16_t special_modes;   /* 18: MODE[7:5], PHYAD[4:0] (default 1). */
    uint16_t special_ctrl;    /* 27: VCOOFF_LP bit 10; XPOL bit 4 is RO. */
    uint16_t special_status;  /* 31: reserved RW bits 11:5 (default 0x40). */
    qemu_irq irq;
""")

# 2. read cases
replace("hw/net/lan9118_phy.c",
        """    case 17:
    case 18:
    case 27:
    case 31:
        qemu_log_mask(LOG_UNIMP, "%s: reg %d not implemented\\n",
                      __func__, reg);
        val = 0;
        break;
""",
        """    case 17: /* Mode Control/Status: ENERGYON mirrors link state. */
        val = (s->mode_ctrl & ~2) | (s->link_down ? 0 : 2);
        break;
    case 18: /* Special Modes: PHY mode and SMI address. */
        val = s->special_modes;
        break;
    case 27: /* Special Control/Status: lower nibble reads back 1011b. */
        val = s->special_ctrl | 0x0b;
        break;
    case 31: /* PHY Special Control/Status: autodone + HCDSPEED. */
        val = s->special_status & ~(0x1f << 2 | 1 << 12);
        if (!s->link_down) {
            if (s->status & MII_BMSR_AN_COMP) {
                val |= 1 << 12;
            }
            if (s->status & MII_BMSR_100TX_FD) {
                val |= 6 << 2; /* 100Base-TX full duplex */
            } else if (s->status & MII_BMSR_100TX_HD) {
                val |= 2 << 2; /* 100Base-TX half duplex */
            } else if (s->status & MII_BMSR_10T_FD) {
                val |= 5 << 2; /* 10Base-T full duplex */
            } else if (s->status & MII_BMSR_10T_HD) {
                val |= 1 << 2; /* 10Base-T half duplex */
            }
        }
        break;
""")

# 3. write cases
replace("hw/net/lan9118_phy.c",
        """    case 17:
    case 18:
    case 27:
    case 31:
        qemu_log_mask(LOG_UNIMP, "%s: reg %d not implemented\\n",
                      __func__, reg);
        break;
""",
        """    case 17: /* Only EDPWRDOWN is writable; ENERGYON is read-only. */
        s->mode_ctrl = val & (1 << 13);
        break;
    case 18: /* MODE[7:5] + PHYAD[4:0], not affected by software reset. */
        s->special_modes = val & 0x00ff;
        break;
    case 27: /* Only VCOOFF_LP is writable; XPOL and 3:0 are read-only. */
        s->special_ctrl = val & (1 << 10);
        break;
    case 31: /* Only reserved bits 11:5 are writable (0000010b on reset). */
        s->special_status = val & (0x7f << 5);
        break;
""")

# 4. reset defaults
replace("hw/net/lan9118_phy.c",
        """    s->int_mask = 0;
    s->ints = 0;
    lan9118_phy_update_link(s, s->link_down);
""",
        """    s->int_mask = 0;
    s->ints = 0;
    s->mode_ctrl = 0;
    if (s->special_modes == 0) {
        s->special_modes = 1;    /* PHYAD = 00001b; survives software reset */
    }
    s->special_ctrl = 0;
    s->special_status = 1 << 6;  /* reserved bits 11:5 = 0000010b */
    lan9118_phy_update_link(s, s->link_down);
""")

# 5. migration state (bump version_id to 2 while keeping v1 loadable)
replace("hw/net/lan9118_phy.c",
        """    .version_id = 1,
    .minimum_version_id = 1,""",
        """    .version_id = 2,
    .minimum_version_id = 1,""")

replace("hw/net/lan9118_phy.c",
        """        VMSTATE_UINT16(int_mask, Lan9118PhyState),
        VMSTATE_BOOL(link_down, Lan9118PhyState),
""",
        """        VMSTATE_UINT16(int_mask, Lan9118PhyState),
        VMSTATE_UINT16_V(mode_ctrl, Lan9118PhyState, 2),
        VMSTATE_UINT16_V(special_modes, Lan9118PhyState, 2),
        VMSTATE_UINT16_V(special_ctrl, Lan9118PhyState, 2),
        VMSTATE_UINT16_V(special_status, Lan9118PhyState, 2),
        VMSTATE_BOOL(link_down, Lan9118PhyState),
""")

print("LAN9118 vendor PHY registers implemented")
