#ifndef LOSSLESS_CODEC_H
#define LOSSLESS_CODEC_H

#include <stddef.h>
#include <stdint.h>

#include "bitstream.h"

#define LOCO_TOTAL_CTX 366

typedef struct {
    int32_t min_val;
    int32_t max_val;
    int32_t range;
    int32_t half_range;
    int32_t neg_half_range;
    int qbpp;
    uint32_t q_limit;
    int32_t t1;
    int32_t t2;
    int32_t t3;
    int run_idx;
    int32_t A[LOCO_TOTAL_CTX];
    int32_t B[LOCO_TOTAL_CTX];
    int32_t C[LOCO_TOTAL_CTX];
    int32_t N[LOCO_TOTAL_CTX];
} LOCO_STATE;

void rct_forward(const uint16_t *r, const uint16_t *g, const uint16_t *b,
                 int32_t *y, int32_t *co, int32_t *cg, size_t count);

void rct_inverse(const int32_t *y, const int32_t *co, const int32_t *cg,
                 uint16_t *r, uint16_t *g, uint16_t *b, size_t count);

void loco_state_init(LOCO_STATE *st, int32_t min_val, int32_t max_val);

int loco_encode_row(BIT_WRITER *bw, LOCO_STATE *st,
                    const int32_t *cur, const int32_t *prev, size_t cols);

int loco_decode_row(BIT_READER *br, LOCO_STATE *st,
                    int32_t *cur, const int32_t *prev, size_t cols);

#endif
