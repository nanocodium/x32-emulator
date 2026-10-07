/*
 * SHARC (ADSP-2137x) SPI slave stub for the X32 DSP bus (CSPI1).
 *
 * See x32_dsp.h for the handshake description.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "migration/vmstate.h"
#include "hw/ssi/x32_dsp.h"

#define DSP_HS_MAGIC 0xFEDCBA98u
#define DSP_HS_REPLY 0x0000073Eu
#define DSP_LOG_WORDS 40000

static void x32_dsp_process_word(X32DspState *s, uint32_t word)
{
    if (getenv("X32_DSP_LOGTRAFFIC") && s->words < DSP_LOG_WORDS) {
        fprintf(stderr, "DSP word %u: %08x\n", s->words, word);
    }
    if (s->booted) {
        s->rt_words++;
    }
    s->words++;

    if (word == DSP_HS_MAGIC) {
        s->handshake = true;
        s->hs_count = 0;
        s->resp = 0;
        s->booted = false;
        s->rt_words = 0;
        if (getenv("X32_DSP_DEBUG")) {
            fprintf(stderr, "DSP handshake start\n");
        }
        return;
    }

    if (!s->handshake) {
        return;
    }

    {
        static const uint32_t expect[5] = { 0x0009800cu, 0x00000002u, 0, 0, 0 };
        int idx = s->hs_count;

        if (idx >= 5 || word != expect[idx]) {
            /* false positive inside the LDR stream */
            s->handshake = false;
            s->resp = 0;
            return;
        }
    }

    s->hs_count++;
    /* The reply word for RX index 5 is prepared after TX word 4. */
    if (s->hs_count == 4) {
        s->resp = DSP_HS_REPLY;
    } else {
        s->resp = 0;
    }
    if (s->hs_count >= 5) {
        s->handshake = false;
        s->booted = true;
        s->rt_words = 0;
        if (getenv("X32_DSP_DEBUG")) {
            fprintf(stderr, "DSP handshake complete (%u words total)\n",
                    s->words);
        }
    }
}

static uint32_t x32_dsp_transfer(SSIPeripheral *dev, uint32_t value)
{
    X32DspState *s = X32_DSP(dev);
    uint8_t in = value & 0xff;
    uint8_t out = (s->resp >> (24 - 8 * s->byte_idx)) & 0xff;

    s->cur_word = (s->cur_word << 8) | in;
    s->byte_idx++;
    if (s->byte_idx == 4) {
        s->byte_idx = 0;
        x32_dsp_process_word(s, s->cur_word);
        s->cur_word = 0;
    }

    return out;
}

static int x32_dsp_cs_polarity(SSIPeripheral *dev, bool level)
{
    return 1; /* active low */
}

static void x32_dsp_realize(SSIPeripheral *dev, Error **errp)
{
    X32DspState *s = X32_DSP(dev);

    s->cur_word = 0;
    s->byte_idx = 0;
    s->resp = 0;
    s->handshake = false;
    s->hs_count = 0;
    s->words = 0;
}

static const VMStateDescription vmstate_x32_dsp = {
    .name = "x32-dsp",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(cur_word, X32DspState),
        VMSTATE_INT32(byte_idx, X32DspState),
        VMSTATE_UINT32(resp, X32DspState),
        VMSTATE_BOOL(handshake, X32DspState),
        VMSTATE_INT32(hs_count, X32DspState),
        VMSTATE_UINT32(words, X32DspState),
        VMSTATE_BOOL(booted, X32DspState),
        VMSTATE_UINT32(rt_words, X32DspState),
        VMSTATE_END_OF_LIST()
    }
};

static void x32_dsp_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(klass);

    k->realize = x32_dsp_realize;
    k->transfer = x32_dsp_transfer;
    k->set_cs = x32_dsp_cs_polarity;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_x32_dsp;
}

static const TypeInfo x32_dsp_types[] = {
    {
        .name          = TYPE_X32_DSP,
        .parent        = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(X32DspState),
        .class_init    = x32_dsp_class_init,
    },
};

DEFINE_TYPES(x32_dsp_types)
