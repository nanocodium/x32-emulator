/*
 * Freescale eSDHC controller for i.MX25 (used by the Behringer X32 firmware).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "exec/address-spaces.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/sd/fsl_esdhc.h"

/* Register offsets */
#define ESDHC_DSADDR        0x00
#define ESDHC_BLKATTR       0x04
#define ESDHC_CMDARG        0x08
#define ESDHC_XFERTYP       0x0C
#define ESDHC_CMDRSP0       0x10
#define ESDHC_CMDRSP1       0x14
#define ESDHC_CMDRSP2       0x18
#define ESDHC_CMDRSP3       0x1C
#define ESDHC_DATPORT       0x20
#define ESDHC_PRSSTAT       0x24
#define ESDHC_PROCTL        0x28
#define ESDHC_SYSCTL        0x2C
#define ESDHC_IRQSTAT       0x30
#define ESDHC_IRQSTATEN     0x34
#define ESDHC_IRQSIGEN      0x38
#define ESDHC_AUTOC12ERR    0x3C
#define ESDHC_HOSTCAPBLT    0x40
#define ESDHC_WML           0x44
#define ESDHC_FEVT          0x48
#define ESDHC_ADMAERR       0x4C
#define ESDHC_ADMASYSADDR   0x50

/* XFERTYP bits (i.MX25 eSDHC: matches real X32 CMD18=0x12220036) */
#define XFERTYP_DMAEN       (1u << 0)
#define XFERTYP_BCEN        (1u << 1)
#define XFERTYP_AC12EN      (1u << 2)
#define XFERTYP_DTDSEL      (1u << 4)
#define XFERTYP_MSBSEL      (1u << 5)
#define XFERTYP_RSPTYP_MASK (3u << 16)
#define XFERTYP_DPSEL       (1u << 21)
#define XFERTYP_CMDINX_MASK (0x3fu << 24)

/* PROCTL bits */
#define PROCTL_DMAS_MASK    (3u << 8)
#define PROCTL_DMAS_SDMA    (0u << 8)
#define PROCTL_DMAS_ADMA2   (2u << 8)

/* IRQSTAT bits */
#define IRQSTAT_CC          (1u << 0)
#define IRQSTAT_TC          (1u << 1)
#define IRQSTAT_BGE         (1u << 2)
#define IRQSTAT_DINT        (1u << 3)
#define IRQSTAT_BWR         (1u << 4)
#define IRQSTAT_BRR         (1u << 5)
#define IRQSTAT_CINT        (1u << 8)
#define IRQSTAT_CTOE        (1u << 16)
#define IRQSTAT_DTOE        (1u << 20)
#define IRQSTAT_DMAE        (1u << 28)

/* PRSSTAT bits (IMX25RM table 19-11) */
#define PRSSTAT_CIHB        (1u << 0)
#define PRSSTAT_CDIHB       (1u << 1)
#define PRSSTAT_DLA         (1u << 2)
#define PRSSTAT_SDSTB       (1u << 3)
#define PRSSTAT_WTA         (1u << 8)
#define PRSSTAT_RTA         (1u << 9)
#define PRSSTAT_BWEN        (1u << 10)
#define PRSSTAT_BREN        (1u << 11)
#define PRSSTAT_CINS        (1u << 16)
#define PRSSTAT_CDPL        (1u << 18)

#define ESDHC_CAPABILITIES  0x07e20000u

#define ESDHC_MAX_BLOCK     0x2000

static void esdhc_update_irq(FslEsdhcState *s)
{
    qemu_set_irq(s->irq, (s->irqstat & s->irqstaten & s->irqsigen) != 0);
}

static void esdhc_reset_data(FslEsdhcState *s)
{
    g_free(s->blk);
    s->blk = NULL;
    s->blk_len = 0;
    s->blk_pos = 0;
    s->blocks_left = 0;
    s->data_active = false;
    s->data_from_card = false;
    s->auto_cmd12 = false;
}

static inline bool esdhc_debug(void)
{
    static int v = -1;
    if (v < 0) {
        v = (getenv("X32_ESDHC_DEBUG") != NULL) ? 1 : 0;
    }
    return v != 0;
}

/* The stock firmware uses counted CMD18/CMD25 transfers and expects the
 * controller to stop them (auto CMD12), which is what the eSDHC does when
 * a block count is active. */
static void esdhc_auto_cmd12(FslEsdhcState *s)
{
    SDRequest req = { .cmd = 12, .arg = 0 };
    uint8_t resp[16];

    if (s->transfer_cmd != 18 && s->transfer_cmd != 25) {
        return;
    }
    if (esdhc_debug()) {
        fprintf(stderr, "  auto CMD12 (cmd=%u)\n", s->transfer_cmd);
    }
    sdbus_do_command(&s->sdbus, &req, resp);
    s->auto_cmd12 = false;
    s->transfer_cmd = 0;
}

static void esdhc_fetch_read_block(FslEsdhcState *s)
{
    if (!s->data_active || !s->data_from_card) {
        return;
    }
    if (!sdbus_data_ready(&s->sdbus)) {
        return;
    }
    s->blk_len = s->blk_size;
    s->blk_pos = 0;
    if (esdhc_debug()) {
        fprintf(stderr, "  fetch block left=%u open=%d size=%u\n",
                s->blocks_left, s->open_ended, s->blk_size);
    }
    sdbus_read_data(&s->sdbus, s->blk, s->blk_len);
    s->irqstat |= IRQSTAT_BRR;
    if (s->blocks_left > 0) {
        s->blocks_left--;
    }
    if (s->blocks_left == 0 && !s->open_ended) {
        /* last block of a counted transfer is delivered from the buffer */
    }
}

/* Perform synchronous SDMA (DMAS=0) or ADMA2 (DMAS=2) transfer when
 * XFERTYP_DMAEN is set, matching IMX25RM eSDHC DMA descriptor rules. */
static void esdhc_do_sdma(FslEsdhcState *s, uint32_t blk_size, uint32_t blk_cnt)
{
    uint32_t addr = s->dsaddr;
    uint32_t total = blk_size * (blk_cnt ? blk_cnt : 1u);
    uint8_t *buf = g_malloc(blk_size);
    bool err = false;

    for (uint32_t rem = total; rem > 0; ) {
        uint32_t chunk = MIN(rem, blk_size);
        if (s->data_from_card) {
            if (!sdbus_data_ready(&s->sdbus)) {
                s->irqstat |= IRQSTAT_DTOE;
                err = true;
                break;
            }
            sdbus_read_data(&s->sdbus, buf, chunk);
            address_space_write(&address_space_memory, addr,
                                MEMTXATTRS_UNSPECIFIED, buf, chunk);
        } else {
            address_space_read(&address_space_memory, addr,
                               MEMTXATTRS_UNSPECIFIED, buf, chunk);
            sdbus_write_data(&s->sdbus, buf, chunk);
        }
        addr += chunk;
        rem -= chunk;
    }
    g_free(buf);
    s->dsaddr = addr;
    s->data_active = false;
    if (!err) {
        s->irqstat |= IRQSTAT_DINT | IRQSTAT_TC;
        if (s->auto_cmd12) {
            esdhc_auto_cmd12(s);
        }
    }
}

static void esdhc_do_adma2(FslEsdhcState *s, uint32_t blk_size, uint32_t blk_cnt)
{
    uint32_t desc_addr = s->admasysaddr;
    uint32_t total = blk_size * (blk_cnt ? blk_cnt : 1u);
    uint32_t card_pos = 0;
    uint8_t *blk_buf = g_malloc(blk_size);
    uint32_t blk_off = 0;
    bool gen_int = false;
    bool err = false;

    for (int guard = 0; guard < 4096; guard++) {
        uint8_t raw[8];
        address_space_read(&address_space_memory, desc_addr,
                           MEMTXATTRS_UNSPECIFIED, raw, 8);
        uint16_t attr = lduw_le_p(raw);
        uint16_t len = lduw_le_p(raw + 2);
        uint32_t ptr = ldl_le_p(raw + 4);
        if (!(attr & 0x01)) { /* Valid bit */
            s->admaerr |= 0x01;
            s->irqstat |= IRQSTAT_DMAE;
            err = true;
            break;
        }
        if (attr & 0x04) {
            gen_int = true;
        }
        uint16_t act = (attr >> 4) & 0x03;
        if (act == 0x03) { /* LINK */
            desc_addr = ptr;
            continue;
        }
        if (act == 0x02) { /* TRAN */
            uint32_t n = (len == 0) ? 65536u : (uint32_t)len;
            uint32_t left = n;
            while (left > 0 && card_pos < total) {
                if (s->data_from_card) {
                    if (blk_off == 0) {
                        if (!sdbus_data_ready(&s->sdbus)) {
                            s->irqstat |= IRQSTAT_DTOE;
                            err = true;
                            left = 0;
                            card_pos = total;
                            break;
                        }
                        sdbus_read_data(&s->sdbus, blk_buf, blk_size);
                    }
                    uint32_t take = MIN(left, blk_size - blk_off);
                    address_space_write(&address_space_memory, ptr,
                                        MEMTXATTRS_UNSPECIFIED,
                                        blk_buf + blk_off, take);
                    blk_off = (blk_off + take) % blk_size;
                    ptr += take;
                    left -= take;
                    card_pos += take;
                } else {
                    uint32_t take = MIN(left, blk_size - blk_off);
                    address_space_read(&address_space_memory, ptr,
                                       MEMTXATTRS_UNSPECIFIED,
                                       blk_buf + blk_off, take);
                    blk_off += take;
                    ptr += take;
                    left -= take;
                    card_pos += take;
                    if (blk_off >= blk_size) {
                        sdbus_write_data(&s->sdbus, blk_buf, blk_size);
                        blk_off = 0;
                    }
                }
            }
        }
        desc_addr += 8;
        if (attr & 0x02) { /* END */
            break;
        }
    }
    if (!err && !s->data_from_card && blk_off > 0) {
        memset(blk_buf + blk_off, 0, blk_size - blk_off);
        sdbus_write_data(&s->sdbus, blk_buf, blk_size);
    }
    g_free(blk_buf);
    s->admasysaddr = desc_addr;
    s->data_active = false;
    if (!err) {
        s->irqstat |= IRQSTAT_TC | (gen_int ? IRQSTAT_DINT : 0);
        if (s->auto_cmd12) {
            esdhc_auto_cmd12(s);
        }
    }
}

static void esdhc_send_command(FslEsdhcState *s)
{
    SDRequest req;
    uint8_t resp[16];
    int rlen;
    unsigned cmd;

    cmd = (s->xfertyp & XFERTYP_CMDINX_MASK) >> 24;
    req.cmd = cmd;
    req.arg = s->cmdarg;
    if (esdhc_debug()) {
        fprintf(stderr, "ESDHC cmd=%u arg=%08x xfer=%08x blkattr=%08x\n",
                cmd, s->cmdarg, s->xfertyp, s->blkattr);
    }

    rlen = sdbus_do_command(&s->sdbus, &req, resp);
    if (rlen < 0) {
        s->irqstat |= IRQSTAT_CTOE;
        esdhc_update_irq(s);
        return;
    }

    if (cmd == 12) { /* CMD12: stop transmission */
        esdhc_reset_data(s);
        s->irqstat = (s->irqstat & ~(IRQSTAT_BRR | IRQSTAT_BWR)) | IRQSTAT_TC;
    }

    if ((s->xfertyp & XFERTYP_RSPTYP_MASK) != 0) {
        if (rlen == 4) {
            s->cmdrsp[0] = ldl_be_p(&resp[0]);
            s->cmdrsp[1] = s->cmdrsp[2] = s->cmdrsp[3] = 0;
        } else if (rlen == 16) {
            s->cmdrsp[0] = ldl_be_p(&resp[0]);
            s->cmdrsp[1] = ldl_be_p(&resp[4]);
            s->cmdrsp[2] = ldl_be_p(&resp[8]);
            s->cmdrsp[3] = ldl_be_p(&resp[12]);
        }
    }

    s->irqstat |= IRQSTAT_CC;

    if (s->xfertyp & XFERTYP_DPSEL) {
        uint32_t blk_size = s->blkattr & 0x1fff;
        uint32_t blk_cnt = (s->blkattr >> 16) & 0xffff;

        if (blk_size == 0 || blk_size > ESDHC_MAX_BLOCK) {
            blk_size = 512;
        }
        esdhc_reset_data(s);
        s->blk_size = blk_size;
        s->blk_len = blk_size;
        s->blk_pos = 0;
        s->data_active = true;
        s->data_from_card = (s->xfertyp & XFERTYP_DTDSEL) != 0;
        s->open_ended = (blk_cnt == 0);
        s->blocks_left = s->open_ended ? 0 : blk_cnt;
        s->auto_cmd12 = !s->open_ended && !!(s->xfertyp & XFERTYP_AC12EN);
        s->transfer_cmd = cmd;
        if (s->xfertyp & XFERTYP_DMAEN) {
            uint32_t dmas = s->proctl & PROCTL_DMAS_MASK;
            if (dmas == PROCTL_DMAS_ADMA2) {
                esdhc_do_adma2(s, blk_size, blk_cnt);
            } else {
                esdhc_do_sdma(s, blk_size, blk_cnt);
            }
        } else {
            s->blk = g_malloc(blk_size);
            if (s->data_from_card) {
                esdhc_fetch_read_block(s);
            } else {
                s->irqstat |= IRQSTAT_BWR;
            }
        }
    }

    esdhc_update_irq(s);
}

static uint32_t esdhc_prsstat(FslEsdhcState *s)
{
    uint32_t v = PRSSTAT_SDSTB;

    if (sdbus_get_inserted(&s->sdbus)) {
        v |= PRSSTAT_CINS | PRSSTAT_CDPL;
    }
    if (s->data_active) {
        v |= PRSSTAT_DLA | PRSSTAT_CDIHB;
        if (s->data_from_card) {
            v |= PRSSTAT_RTA;
            if (s->blk_pos < s->blk_len) {
                v |= PRSSTAT_BREN;
            }
        } else {
            v |= PRSSTAT_WTA;
            if (s->blk_pos < s->blk_len) {
                v |= PRSSTAT_BWEN;
            }
        }
    }
    if (esdhc_debug()) {
        static uint32_t last;
        if (v != last) {
            fprintf(stderr, "  prsstat -> %08x (active=%d from=%d pos=%zu len=%zu left=%u)\n",
                    v, s->data_active, s->data_from_card, s->blk_pos, s->blk_len, s->blocks_left);
            last = v;
        }
    }
    return v;
}

static uint32_t esdhc_datport_read(FslEsdhcState *s)
{
    uint32_t v = 0;
    size_t n;

    if (!s->data_active || !s->data_from_card || !s->blk) {
        return 0;
    }
    if (esdhc_debug() && s->blk_pos == 0) {
        fprintf(stderr, "  datport read: pos=%zu/%zu left=%u\n",
                s->blk_pos, s->blk_len, s->blocks_left);
    }
    if (s->blk_pos >= s->blk_len) {
        esdhc_fetch_read_block(s);
        if (s->blk_pos >= s->blk_len) {
            return 0;
        }
    }
    n = MIN((size_t)4, s->blk_len - s->blk_pos);
    {
        uint8_t tmp[4] = {0, 0, 0, 0};
        memcpy(tmp, s->blk + s->blk_pos, n);
        v = ldl_le_p(tmp);
    }
    s->blk_pos += n;
    if (s->blk_pos >= s->blk_len) {
        if (!s->open_ended && s->blocks_left == 0) {
            if (esdhc_debug()) {
                fprintf(stderr, "  read transfer complete\n");
            }
            s->irqstat = (s->irqstat & ~IRQSTAT_BRR) | IRQSTAT_TC;
            s->data_active = false;
            if (s->auto_cmd12) {
                esdhc_auto_cmd12(s);
            }
        } else {
            /* Preload the next block so the buffer-ready line stays asserted
             * across block boundaries (the firmware polls PRSSTAT between
             * blocks and would otherwise stall). */
            esdhc_fetch_read_block(s);
        }
    }
    esdhc_update_irq(s);
    return v;
}

static void esdhc_datport_write(FslEsdhcState *s, uint32_t value)
{
    size_t n;

    if (!s->data_active || s->data_from_card || !s->blk) {
        return;
    }
    n = MIN((size_t)4, s->blk_len - s->blk_pos);
    {
        uint8_t tmp[4];
        stl_le_p(tmp, value);
        memcpy(s->blk + s->blk_pos, tmp, n);
    }
    s->blk_pos += n;
    if (s->blk_pos >= s->blk_len) {
        if (esdhc_debug()) {
            fprintf(stderr, "  write block left=%u\n", s->blocks_left);
        }
        sdbus_write_data(&s->sdbus, s->blk, s->blk_len);
        s->blk_pos = 0;
        if (!s->open_ended) {
            if (s->blocks_left > 0) {
                s->blocks_left--;
            }
            if (s->blocks_left == 0) {
                s->irqstat = (s->irqstat & ~IRQSTAT_BWR) | IRQSTAT_TC;
                s->data_active = false;
                if (s->auto_cmd12) {
                    esdhc_auto_cmd12(s);
                }
            }
        }
    }
    esdhc_update_irq(s);
}

static uint64_t fsl_esdhc_read(void *opaque, hwaddr offset, unsigned size)
{
    FslEsdhcState *s = FSL_ESDHC(opaque);

    switch (offset) {
    case ESDHC_DSADDR:
        return s->dsaddr;
    case ESDHC_BLKATTR:
        return s->blkattr;
    case ESDHC_CMDARG:
        return s->cmdarg;
    case ESDHC_XFERTYP:
        return s->xfertyp;
    case ESDHC_CMDRSP0:
        return s->cmdrsp[0];
    case ESDHC_CMDRSP1:
        return s->cmdrsp[1];
    case ESDHC_CMDRSP2:
        return s->cmdrsp[2];
    case ESDHC_CMDRSP3:
        return s->cmdrsp[3];
    case ESDHC_DATPORT:
        return esdhc_datport_read(s);
    case ESDHC_PRSSTAT:
        return esdhc_prsstat(s);
    case ESDHC_PROCTL:
        return s->proctl;
    case ESDHC_SYSCTL:
        return s->sysctl;
    case ESDHC_IRQSTAT:
        return s->irqstat;
    case ESDHC_IRQSTATEN:
        return s->irqstaten;
    case ESDHC_IRQSIGEN:
        return s->irqsigen;
    case ESDHC_AUTOC12ERR:
        return s->autoc12err;
    case ESDHC_HOSTCAPBLT:
        return s->hostcapblt;
    case ESDHC_WML:
        return s->wml;
    case ESDHC_FEVT:
        return s->fevt;
    case ESDHC_ADMAERR:
        return s->admaerr;
    case ESDHC_ADMASYSADDR:
        return s->admasysaddr;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented read @ 0x%" HWADDR_PRIx
                      " size %u\n", __func__, offset, size);
        return 0;
    }
}

static void fsl_esdhc_write(void *opaque, hwaddr offset, uint64_t value,
                            unsigned size)
{
    FslEsdhcState *s = FSL_ESDHC(opaque);
    uint32_t val = value;

    switch (offset) {
    case ESDHC_DSADDR:
        if (esdhc_debug()) {
            fprintf(stderr, "ESDHC dsaddr=%08x\n", val);
        }
        s->dsaddr = val;
        break;
    case ESDHC_BLKATTR:
        s->blkattr = val;
        break;
    case ESDHC_CMDARG:
        s->cmdarg = val;
        break;
    case ESDHC_XFERTYP:
        s->xfertyp = val;
        esdhc_send_command(s);
        break;
    case ESDHC_DATPORT:
        esdhc_datport_write(s, val);
        break;
    case ESDHC_PROCTL:
        s->proctl = val;
        break;
    case ESDHC_SYSCTL:
        s->sysctl = val;
        if (val & (1u << 26)) { /* RSTD */
            esdhc_reset_data(s);
        }
        s->sysctl &= ~(0x0fu << 24); /* resets self-clear */
        break;
    case ESDHC_IRQSTAT:
        s->irqstat &= ~val;
        esdhc_update_irq(s);
        break;
    case ESDHC_IRQSTATEN:
        s->irqstaten = val;
        esdhc_update_irq(s);
        break;
    case ESDHC_IRQSIGEN:
        s->irqsigen = val;
        esdhc_update_irq(s);
        break;
    case ESDHC_AUTOC12ERR:
        break;
    case ESDHC_HOSTCAPBLT:
        break;
    case ESDHC_WML:
        s->wml = val;
        break;
    case ESDHC_FEVT:
        s->fevt = val;
        break;
    case ESDHC_ADMAERR:
        s->admaerr = val;
        break;
    case ESDHC_ADMASYSADDR:
        s->admasysaddr = val;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented write @ 0x%" HWADDR_PRIx
                      " size %u value 0x%x\n", __func__, offset, size, val);
        break;
    }
}

static const MemoryRegionOps fsl_esdhc_ops = {
    .read = fsl_esdhc_read,
    .write = fsl_esdhc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void fsl_esdhc_reset(DeviceState *dev)
{
    FslEsdhcState *s = FSL_ESDHC(dev);

    esdhc_reset_data(s);
    s->dsaddr = 0;
    s->blkattr = 0;
    s->cmdarg = 0;
    s->xfertyp = 0;
    memset(s->cmdrsp, 0, sizeof(s->cmdrsp));
    s->proctl = 0;
    s->sysctl = 0;
    s->irqstat = 0;
    s->irqstaten = 0;
    s->irqsigen = 0;
    s->autoc12err = 0;
    s->hostcapblt = ESDHC_CAPABILITIES;
    s->wml = 0;
    s->fevt = 0;
    s->admaerr = 0;
    s->admasysaddr = 0;
}

static void fsl_esdhc_init(Object *obj)
{
    FslEsdhcState *s = FSL_ESDHC(obj);

    qbus_init(&s->sdbus, sizeof(s->sdbus), TYPE_SD_BUS, DEVICE(s), "sd-bus");

    memory_region_init_io(&s->iomem, obj, &fsl_esdhc_ops, s,
                          TYPE_FSL_ESDHC, 0x100);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static const VMStateDescription vmstate_fsl_esdhc = {
    .name = TYPE_FSL_ESDHC,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(dsaddr, FslEsdhcState),
        VMSTATE_UINT32(blkattr, FslEsdhcState),
        VMSTATE_UINT32(cmdarg, FslEsdhcState),
        VMSTATE_UINT32(xfertyp, FslEsdhcState),
        VMSTATE_UINT32_ARRAY(cmdrsp, FslEsdhcState, 4),
        VMSTATE_UINT32(proctl, FslEsdhcState),
        VMSTATE_UINT32(sysctl, FslEsdhcState),
        VMSTATE_UINT32(irqstat, FslEsdhcState),
        VMSTATE_UINT32(irqstaten, FslEsdhcState),
        VMSTATE_UINT32(irqsigen, FslEsdhcState),
        VMSTATE_UINT32(autoc12err, FslEsdhcState),
        VMSTATE_UINT32(hostcapblt, FslEsdhcState),
        VMSTATE_UINT32(wml, FslEsdhcState),
        VMSTATE_UINT32(fevt, FslEsdhcState),
        VMSTATE_UINT32(admaerr, FslEsdhcState),
        VMSTATE_UINT32(admasysaddr, FslEsdhcState),
        VMSTATE_UINT32_V(blk_size, FslEsdhcState, 2),
        VMSTATE_UINT32_V(blocks_left, FslEsdhcState, 2),
        VMSTATE_BOOL_V(open_ended, FslEsdhcState, 2),
        VMSTATE_BOOL_V(data_active, FslEsdhcState, 2),
        VMSTATE_BOOL_V(data_from_card, FslEsdhcState, 2),
        VMSTATE_BOOL_V(auto_cmd12, FslEsdhcState, 2),
        VMSTATE_UINT32_V(transfer_cmd, FslEsdhcState, 2),
        VMSTATE_END_OF_LIST()
    }
};

static void fsl_esdhc_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, fsl_esdhc_reset);
    dc->vmsd = &vmstate_fsl_esdhc;
}

static const TypeInfo fsl_esdhc_types[] = {
    {
        .name           = TYPE_FSL_ESDHC,
        .parent         = TYPE_SYS_BUS_DEVICE,
        .instance_size  = sizeof(FslEsdhcState),
        .instance_init  = fsl_esdhc_init,
        .class_init     = fsl_esdhc_class_init,
    },
};

DEFINE_TYPES(fsl_esdhc_types)
