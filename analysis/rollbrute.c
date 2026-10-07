#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define MASK 0xFFFFFFFFu
static inline uint32_t u32(uint64_t x){ return (uint32_t)(x & MASK); }

static uint8_t *ct;
static long ctlen;

static inline int printable(uint8_t c){ return (c >= 32 && c <= 126) || c == 9 || c == 10 || c == 13; }

static inline void xtea_dec(uint32_t *v0, uint32_t *v1, const uint32_t *k, int rounds, uint32_t delta, uint32_t total0){
    uint32_t a = *v0, b = *v1;
    uint32_t total = total0;
    for (int i = 0; i < rounds; i++){
        b -= ((((a << 4) ^ (a >> 5)) + a) ^ (total + k[(total >> 11) & 3]));
        total -= delta;
        a -= ((((b << 4) ^ (b >> 5)) + b) ^ (total + k[total & 3]));
    }
    *v0 = a; *v1 = b;
}

static int try_pattern(int pattern, uint32_t step, uint8_t *out, int verbose){
    uint32_t k[4];
    memcpy(k, ct, 0); /* placeholder */
    /* base key passed via globals below */
    extern uint32_t basekey[4];
    memcpy(k, basekey, sizeof(basekey));
    long nblocks = ctlen / 8;
    uint32_t total = 0x9E3779B9u * 4u;
    for (long i = 0; i < nblocks; i++){
        uint32_t c0, c1, d0, d1;
        memcpy(&c0, ct + i*8, 4);
        memcpy(&c1, ct + i*8 + 4, 4);
        uint32_t t = total;
        if (pattern >= 30 && pattern <= 33){
            uint32_t stepv = (pattern==33)? (uint32_t)(0x9E3779B9u) : step;
            if (pattern==30) t = (uint32_t)(0x9E3779B9u*4u + (uint32_t)i*stepv);
            else if (pattern==31) t = (uint32_t)(0x9E3779B9u*4u - (uint32_t)i*stepv);
            else if (pattern==32) t = (uint32_t)(0x9E3779B9u*4u*(uint32_t)(i+1));
            else t = (uint32_t)(0x9E3779B9u*4u + i*stepv);
        }
        d0 = c0; d1 = c1;
        xtea_dec(&d0, &d1, k, 4, 0x9E3779B9u, t);
        uint8_t pb[8];
        memcpy(pb, &d0, 4); memcpy(pb+4, &d1, 4);
        for (int j = 0; j < 8; j++){
            if (!printable(pb[j])){
                if (verbose) fprintf(stderr, "pattern %d step %08x fail at block %ld byte %d value %02x\n", pattern, step, i, j, pb[j]);
                return 0;
            }
        }
        memcpy(out + i*8, pb, 8);
        /* evolve */
        switch(pattern){
            case 0: k[0]+= (step>>24)&0xFF; k[1]+= (step>>16)&0xFF; k[2]+= (step>>8)&0xFF; k[3]+= step&0xFF; break;
            case 1: k[0]+= step&0xFF; k[1]+= (step>>8)&0xFF; k[2]+= (step>>16)&0xFF; k[3]+= (step>>24)&0xFF; break;
            case 2: k[0]+=step; k[1]+=step; k[2]+=step; k[3]+=step; break;
            case 3: k[0]^= (step>>24)&0xFF; k[1]^= (step>>16)&0xFF; k[2]^= (step>>8)&0xFF; k[3]^= step&0xFF; break;
            case 4: k[0]^=step; k[1]^=step; k[2]^=step; k[3]^=step; break;
            case 5: k[1]+= (step>>24)&0xFF; k[2]+= (step>>16)&0xFF; k[3]+= (step>>8)&0xFF; k[0]+= step&0xFF; break;
            case 10: k[0]+= (step>>24)&0xFF; k[1]+= (step>>16)&0xFF; k[2]+= (step>>8)&0xFF; k[3]+= step&0xFF;
                     k[0]+= (step>>24)&0xFF; k[1]+= (step>>16)&0xFF; k[2]+= (step>>8)&0xFF; k[3]+= step&0xFF; break;
            case 11: k[0]+= (step>>24)&0xFF; k[1]+= (step>>16)&0xFF; k[2]+= (step>>8)&0xFF; k[3]+= step&0xFF;
                     break; /* advance already at pair level; 11.. keep semantics identical for now */
            case 20: /* every 32 pairs (512 bytes) - handled below with counter */
            case 21:
            case 22:
            case 23:
            case 24: break;
            case 40: { uint32_t idx=(uint32_t)(i+1); k[0]+= ((step>>24)&0xFF)*idx; k[1]+= ((step>>16)&0xFF)*idx; k[2]+= ((step>>8)&0xFF)*idx; k[3]+= (step&0xFF)*idx; break; }
            case 41: k[0]^=c0; k[1]^=c1; k[2]^=c0; k[3]^=c1; break;
            case 42: k[0]+=c0; k[1]+=c1; k[2]+=c0; k[3]+=c1; break;
            case 43: k[0]^=d0; k[1]^=d1; k[2]^=d0; k[3]^=d1; break;
            case 44: k[0]+=d0; k[1]+=d1; k[2]+=d0; k[3]+=d1; break;
            default: break;
        }
        if (pattern >= 20 && pattern <= 24){
            if (((i+1) % 32) == 0){
                if (pattern==20){ k[0]+= (step>>24)&0xFF; k[1]+= (step>>16)&0xFF; k[2]+= (step>>8)&0xFF; k[3]+= step&0xFF; }
                if (pattern==21){ k[0]+= step&0xFF; k[1]+= (step>>8)&0xFF; k[2]+= (step>>16)&0xFF; k[3]+= (step>>24)&0xFF; }
                if (pattern==22){ k[0]+=step; k[1]+=step; k[2]+=step; k[3]+=step; }
                if (pattern==23){ k[0]^= (step>>24)&0xFF; k[1]^= (step>>16)&0xFF; k[2]^= (step>>8)&0xFF; k[3]^= step&0xFF; }
                if (pattern==24){ k[0]^=step; k[1]^=step; k[2]^=step; k[3]^=step; }
            }
        }
    }
    return 1;
}

uint32_t basekey[4];

int main(int argc, char **argv){
    const char *inpath = argv[1];
    const char *outdir = argv[2];
    uint32_t maxstep = (argc > 3) ? (uint32_t)strtoul(argv[3], NULL, 0) : 0x2000000;
    FILE *f = fopen(inpath, "rb");
    if (!f){ perror("open"); return 1; }
    fseek(f, 0, SEEK_END); ctlen = ftell(f); fseek(f, 0, SEEK_SET);
    ct = malloc(ctlen);
    fread(ct, 1, ctlen, f); fclose(f);
    if (scanf("%x %x %x %x", &basekey[0], &basekey[1], &basekey[2], &basekey[3]) != 4){
        fprintf(stderr, "need 4 hex key words on stdin\n"); return 1;
    }
    uint8_t *out = malloc(ctlen + 8);
    /* sanity: decrypt first block with base key */
    {
        uint32_t d0, d1;
        memcpy(&d0, ct, 4); memcpy(&d1, ct + 4, 4);
        xtea_dec(&d0, &d1, basekey, 4, 0x9E3779B9u, 0x9E3779B9u * 4u);
        printf("block1: %08x %08x  bytes: ", d0, d1);
        uint8_t pb[8]; memcpy(pb, &d0, 4); memcpy(pb + 4, &d1, 4);
        for (int j = 0; j < 8; j++) putchar(printable(pb[j]) ? pb[j] : '.');
        putchar('\n');
    }
    int patterns[] = {0,1,2,3,4,5,10,20,21,22,23,24,40,41,42,43,44,30,31,32};
    long hits = 0;
    for (unsigned pi = 0; pi < sizeof(patterns)/sizeof(patterns[0]); pi++){
        int p = patterns[pi];
        for (uint32_t step = 0; step <= maxstep; step++){
            if (try_pattern(p, step, out, 0)){
                char path[512];
                snprintf(path, sizeof(path), "%s/hit_p%d_s%08x.bin", outdir, p, step);
                FILE *g = fopen(path, "wb");
                fwrite(out, 1, ctlen, g);
                fclose(g);
                printf("HIT pattern=%d step=0x%08x file=%s\n", p, step, path);
                fflush(stdout);
                hits++;
            }
        }
        fprintf(stderr, "pattern %d done\n", p);
    }
    printf("total hits %ld\n", hits);
    return 0;
}
