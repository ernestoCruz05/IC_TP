#include "lossless_codec.h"

#define RUN_INTR_CTX 365
#define RESET_LIMIT  64

static const int J_TABLE[32] = {
    0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    4, 4, 5, 5, 6, 6, 7, 7, 8, 9, 10, 11, 12, 13, 14, 15
};

static inline int32_t floor_div2(int32_t x)
{
    return (x >= 0) ? (x / 2) : -((-x + 1) / 2);
}

void rct_forward(const uint16_t *r, const uint16_t *g, const uint16_t *b,
                 int32_t *y, int32_t *co, int32_t *cg, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        int32_t rv = (int32_t)r[i];
        int32_t gv = (int32_t)g[i];
        int32_t bv = (int32_t)b[i];
        int32_t c_o = rv - bv;
        int32_t t = bv + floor_div2(c_o);
        int32_t c_g = gv - t;
        int32_t y_v = t + floor_div2(c_g);
        y[i] = y_v;
        co[i] = c_o;
        cg[i] = c_g;
    }
}

void rct_inverse(const int32_t *y, const int32_t *co, const int32_t *cg,
                 uint16_t *r, uint16_t *g, uint16_t *b, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        int32_t y_v = y[i];
        int32_t c_o = co[i];
        int32_t c_g = cg[i];
        int32_t t = y_v - floor_div2(c_g);
        int32_t gv = c_g + t;
        int32_t bv = t - floor_div2(c_o);
        int32_t rv = bv + c_o;
        r[i] = (uint16_t)rv;
        g[i] = (uint16_t)gv;
        b[i] = (uint16_t)bv;
    }
}

static int ceil_log2_u32(uint32_t v)
{
    int bits = 0;
    uint32_t p = 1;
    while (p < v && bits < 31) {
        p <<= 1;
        bits++;
    }
    return bits;
}

void loco_state_init(LOCO_STATE *st, int32_t min_val, int32_t max_val)
{
    st->min_val = min_val;
    st->max_val = max_val;
    st->range = max_val - min_val + 1;
    st->half_range = (st->range - 1) / 2;
    st->neg_half_range = -(st->range / 2);
    st->run_idx = 0;

    st->qbpp = ceil_log2_u32((uint32_t)st->range);
    if (st->qbpp < 1) {
        st->qbpp = 1;
    }
    int limit = 2 * (st->qbpp + (st->qbpp > 8 ? st->qbpp : 8));
    st->q_limit = (uint32_t)(limit - st->qbpp - 1);

    int32_t max_span = st->range - 1;
    if (max_span >= 128) {
        int32_t factor = (max_span < 4095 ? max_span : 4095) + 128;
        factor /= 256;
        if (factor < 1) factor = 1;
        st->t1 = factor * (3 - 2) + 2;
        st->t2 = factor * (7 - 3) + 3;
        st->t3 = factor * (21 - 4) + 4;
    } else {
        int32_t factor = 256 / (max_span + 1);
        if (factor < 1) factor = 1;
        st->t1 = (3 / factor) > 2 ? (3 / factor) : 2;
        st->t2 = (7 / factor) > 3 ? (7 / factor) : 3;
        st->t3 = (21 / factor) > 4 ? (21 / factor) : 4;
    }

    int32_t init_a = (st->range + 32) / 64;
    if (init_a < 2) {
        init_a = 2;
    }
    for (int i = 0; i < LOCO_TOTAL_CTX; i++) {
        st->A[i] = init_a;
        st->B[i] = 0;
        st->C[i] = 0;
        st->N[i] = 1;
    }
}

static inline int quantize_grad(const LOCO_STATE *st, int32_t g)
{
    if (g <= -st->t3) return -4;
    if (g <= -st->t2) return -3;
    if (g <= -st->t1) return -2;
    if (g < 0)        return -1;
    if (g == 0)       return 0;
    if (g < st->t1)   return 1;
    if (g < st->t2)   return 2;
    if (g < st->t3)   return 3;
    return 4;
}

static inline int get_context(const LOCO_STATE *st,
                              int32_t g1, int32_t g2, int32_t g3,
                              int *sign_out)
{
    int q1 = quantize_grad(st, g1);
    int q2 = quantize_grad(st, g2);
    int q3 = quantize_grad(st, g3);

    int sign = 1;
    if (q1 < 0 || (q1 == 0 && q2 < 0) || (q1 == 0 && q2 == 0 && q3 < 0)) {
        q1 = -q1;
        q2 = -q2;
        q3 = -q3;
        sign = -1;
    }
    *sign_out = sign;
    return (q1 * 9 + q2) * 9 + q3;
}

static inline int32_t med_predict(int32_t a, int32_t b, int32_t c)
{
    int32_t min_ab = (a < b) ? a : b;
    int32_t max_ab = (a > b) ? a : b;
    if (c >= max_ab) {
        return min_ab;
    }
    if (c <= min_ab) {
        return max_ab;
    }
    return a + b - c;
}

static inline int compute_k(const LOCO_STATE *st, int ctx)
{
    int k = 0;
    int32_t n = st->N[ctx];
    int32_t a = st->A[ctx];
    while ((n << k) < a && k < st->qbpp) {
        k++;
    }
    return k;
}

static inline void update_ctx(LOCO_STATE *st, int ctx, int32_t err)
{
    st->B[ctx] += err;
    st->A[ctx] += (err < 0) ? -err : err;
    if (st->N[ctx] == RESET_LIMIT) {
        st->A[ctx] >>= 1;
        if (st->B[ctx] >= 0) {
            st->B[ctx] >>= 1;
        } else {
            st->B[ctx] = -((1 - st->B[ctx]) >> 1);
        }
        st->N[ctx] >>= 1;
    }
    st->N[ctx]++;

    if (st->B[ctx] <= -st->N[ctx]) {
        st->B[ctx] += st->N[ctx];
        if (st->C[ctx] > -128) {
            st->C[ctx]--;
        }
        if (st->B[ctx] <= -st->N[ctx]) {
            st->B[ctx] = -st->N[ctx] + 1;
        }
    } else if (st->B[ctx] > 0) {
        st->B[ctx] -= st->N[ctx];
        if (st->C[ctx] < 127) {
            st->C[ctx]++;
        }
        if (st->B[ctx] > 0) {
            st->B[ctx] = 0;
        }
    }
}

static inline int write_golomb(BIT_WRITER *bw, const LOCO_STATE *st,
                               uint32_t mapped, int k)
{
    uint32_t q = mapped >> k;
    if (q < st->q_limit) {
        if (!bw_write_unary(bw, q)) {
            return 0;
        }
        return bw_write_bits(bw, mapped, k);
    }
    if (!bw_write_unary(bw, st->q_limit)) {
        return 0;
    }
    return bw_write_bits(bw, mapped - 1u, st->qbpp);
}

static inline int read_golomb(BIT_READER *br, const LOCO_STATE *st,
                              int k, uint32_t *mapped_out)
{
    uint32_t q = 0;
    if (!br_read_unary(br, st->q_limit, &q)) {
        return 0;
    }
    if (q < st->q_limit) {
        uint32_t r = 0;
        if (!br_read_bits(br, k, &r)) {
            return 0;
        }
        *mapped_out = (q << k) | r;
        return 1;
    }
    uint32_t v = 0;
    if (!br_read_bits(br, st->qbpp, &v)) {
        return 0;
    }
    *mapped_out = v + 1u;
    return 1;
}

static inline int32_t mod_reduce(const LOCO_STATE *st, int32_t err)
{
    if (err < st->neg_half_range) {
        err += st->range;
    } else if (err > st->half_range) {
        err -= st->range;
    }
    return err;
}

static inline int32_t mod_reconstruct(const LOCO_STATE *st, int32_t val)
{
    if (val < st->min_val) {
        val += st->range;
    } else if (val > st->max_val) {
        val -= st->range;
    }
    return val;
}

static inline uint32_t map_error(const LOCO_STATE *st, int ctx, int k,
                                 int32_t err)
{
    if (k == 0 && 2 * st->B[ctx] <= -st->N[ctx]) {
        return (err >= 0) ? (uint32_t)(2 * err + 1)
                          : (uint32_t)(-2 * (err + 1));
    }
    return (err >= 0) ? (uint32_t)(2 * err) : (uint32_t)(-2 * err - 1);
}

static inline int32_t unmap_error(const LOCO_STATE *st, int ctx, int k,
                                  uint32_t mapped)
{
    if (k == 0 && 2 * st->B[ctx] <= -st->N[ctx]) {
        return (mapped & 1u) ? (int32_t)(mapped / 2)
                             : -(int32_t)(mapped / 2) - 1;
    }
    return (mapped & 1u) ? -(int32_t)((mapped + 1u) / 2)
                         : (int32_t)(mapped / 2);
}

int loco_encode_row(BIT_WRITER *bw, LOCO_STATE *st,
                    const int32_t *cur, const int32_t *prev, size_t cols)
{
    if (st->min_val == st->max_val) {
        return 1;
    }

    size_t col = 0;
    while (col < cols) {
        int32_t b = (prev != NULL) ? prev[col] : 0;
        int32_t a = (col > 0) ? cur[col - 1] : b;
        int32_t c = (prev != NULL && col > 0) ? prev[col - 1] : 0;
        int32_t d = (prev != NULL) ? ((col + 1 < cols) ? prev[col + 1] : b)
                                   : 0;

        int32_t g1 = d - b;
        int32_t g2 = b - c;
        int32_t g3 = c - a;

        if (g1 == 0 && g2 == 0 && g3 == 0) {
            size_t run_len = 0;
            while (col + run_len < cols && cur[col + run_len] == a) {
                run_len++;
            }
            size_t rem = run_len;
            while (rem >= ((size_t)1 << J_TABLE[st->run_idx])) {
                if (!bw_write_bit(bw, 1)) {
                    return 0;
                }
                rem -= ((size_t)1 << J_TABLE[st->run_idx]);
                if (st->run_idx < 31) {
                    st->run_idx++;
                }
            }
            if (col + run_len == cols) {
                if (rem > 0 && !bw_write_bit(bw, 1)) {
                    return 0;
                }
                col += run_len;
                break;
            }

            if (!bw_write_bit(bw, 0)) {
                return 0;
            }
            if (!bw_write_bits(bw, (uint32_t)rem, J_TABLE[st->run_idx])) {
                return 0;
            }
            if (st->run_idx > 0) {
                st->run_idx--;
            }
            col += run_len;

            int32_t x = cur[col];
            int32_t err = mod_reduce(st, x - a);
            int k = compute_k(st, RUN_INTR_CTX);
            uint32_t mapped = map_error(st, RUN_INTR_CTX, k, err);
            if (!write_golomb(bw, st, mapped, k)) {
                return 0;
            }
            update_ctx(st, RUN_INTR_CTX, err);
            col++;
            continue;
        }

        int sign = 1;
        int ctx = get_context(st, g1, g2, g3, &sign);
        int32_t px = med_predict(a, b, c) + sign * st->C[ctx];
        if (px > st->max_val) {
            px = st->max_val;
        } else if (px < st->min_val) {
            px = st->min_val;
        }

        int32_t err = mod_reduce(st, sign * (cur[col] - px));
        int k = compute_k(st, ctx);
        uint32_t mapped = map_error(st, ctx, k, err);
        if (!write_golomb(bw, st, mapped, k)) {
            return 0;
        }
        update_ctx(st, ctx, err);
        col++;
    }

    return 1;
}

int loco_decode_row(BIT_READER *br, LOCO_STATE *st,
                    int32_t *cur, const int32_t *prev, size_t cols)
{
    if (st->min_val == st->max_val) {
        for (size_t col = 0; col < cols; col++) {
            cur[col] = st->min_val;
        }
        return 1;
    }

    size_t col = 0;
    while (col < cols) {
        int32_t b = (prev != NULL) ? prev[col] : 0;
        int32_t a = (col > 0) ? cur[col - 1] : b;
        int32_t c = (prev != NULL && col > 0) ? prev[col - 1] : 0;
        int32_t d = (prev != NULL) ? ((col + 1 < cols) ? prev[col + 1] : b)
                                   : 0;

        int32_t g1 = d - b;
        int32_t g2 = b - c;
        int32_t g3 = c - a;

        if (g1 == 0 && g2 == 0 && g3 == 0) {
            int interrupted = 0;
            while (col < cols) {
                uint32_t bit = 0;
                if (!br_read_bit(br, &bit)) {
                    return 0;
                }
                if (bit == 1) {
                    size_t step = (size_t)1 << J_TABLE[st->run_idx];
                    if (col + step <= cols) {
                        for (size_t s = 0; s < step; s++) {
                            cur[col++] = a;
                        }
                        if (st->run_idx < 31) {
                            st->run_idx++;
                        }
                    } else {
                        while (col < cols) {
                            cur[col++] = a;
                        }
                    }
                } else {
                    uint32_t rem = 0;
                    if (!br_read_bits(br, J_TABLE[st->run_idx], &rem)) {
                        return 0;
                    }
                    if (col + rem >= cols) {
                        return 0;
                    }
                    for (uint32_t s = 0; s < rem; s++) {
                        cur[col++] = a;
                    }
                    if (st->run_idx > 0) {
                        st->run_idx--;
                    }
                    interrupted = 1;
                    break;
                }
            }
            if (!interrupted) {
                break;
            }

            int k = compute_k(st, RUN_INTR_CTX);
            uint32_t mapped = 0;
            if (!read_golomb(br, st, k, &mapped)) {
                return 0;
            }
            int32_t err = unmap_error(st, RUN_INTR_CTX, k, mapped);
            cur[col] = mod_reconstruct(st, a + err);
            update_ctx(st, RUN_INTR_CTX, err);
            col++;
            continue;
        }

        int sign = 1;
        int ctx = get_context(st, g1, g2, g3, &sign);
        int32_t px = med_predict(a, b, c) + sign * st->C[ctx];
        if (px > st->max_val) {
            px = st->max_val;
        } else if (px < st->min_val) {
            px = st->min_val;
        }

        int k = compute_k(st, ctx);
        uint32_t mapped = 0;
        if (!read_golomb(br, st, k, &mapped)) {
            return 0;
        }
        int32_t err = unmap_error(st, ctx, k, mapped);
        cur[col] = mod_reconstruct(st, px + sign * err);
        update_ctx(st, ctx, err);
        col++;
    }

    return 1;
}
