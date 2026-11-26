#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bitstream.h"
#include "lossless_codec.h"

#define FLAG_IS_RAW     (1u << 0)
#define FLAG_IS_PPM     (1u << 1)
#define FLAG_BIG_ENDIAN (1u << 2)
#define FLAG_USE_RCT    (1u << 3)

static int read_u32_be(FILE *file, uint32_t *value)
{
    uint8_t b[4];
    if (fread(b, 1, 4, file) != 4) {
        return 0;
    }
    *value = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
             ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    return 1;
}

static int write_row_samples(FILE *out, uint8_t *raw_buf, size_t row_bytes,
                             uint16_t *const pix_row[3], size_t cols,
                             size_t channel_count, int two_bytes,
                             int big_endian)
{
    size_t pos = 0;
    for (size_t col = 0; col < cols; col++) {
        for (size_t c = 0; c < channel_count; c++) {
            uint16_t s = pix_row[c][col];
            if (!two_bytes) {
                raw_buf[pos++] = (uint8_t)(s & 0xffu);
            } else if (big_endian) {
                raw_buf[pos++] = (uint8_t)((s >> 8) & 0xffu);
                raw_buf[pos++] = (uint8_t)(s & 0xffu);
            } else {
                raw_buf[pos++] = (uint8_t)(s & 0xffu);
                raw_buf[pos++] = (uint8_t)((s >> 8) & 0xffu);
            }
        }
    }
    return fwrite(raw_buf, 1, row_bytes, out) == row_bytes;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s compressed_file output_img\n", argv[0]);
        return 2;
    }

    const char *input_path = argv[1];
    const char *output_path = argv[2];
    if (strcmp(input_path, output_path) == 0) {
        fprintf(stderr, "%s: input and output must be different files\n",
                argv[0]);
        return 2;
    }

    int result = 1;
    FILE *in = fopen(input_path, "rb");
    FILE *out = NULL;
    uint8_t *orig_header = NULL;
    uint8_t *raw_buf = NULL;
    uint16_t *pix_row[3] = {NULL, NULL, NULL};
    int32_t *cur_row[3] = {NULL, NULL, NULL};
    int32_t *prev_row[3] = {NULL, NULL, NULL};
    LOCO_STATE *states = NULL;

    if (in == NULL) {
        perror(input_path);
        return 1;
    }

    char magic[4];
    int flags_byte;
    int bits_byte;
    uint32_t rows_u32 = 0;
    uint32_t cols_u32 = 0;
    uint32_t max_val_u32 = 0;
    uint32_t hdr_len_u32 = 0;

    if (fread(magic, 1, 4, in) != 4 || memcmp(magic, "IL02", 4) != 0 ||
        (flags_byte = fgetc(in)) == EOF ||
        (bits_byte = fgetc(in)) == EOF ||
        !read_u32_be(in, &rows_u32) ||
        !read_u32_be(in, &cols_u32) ||
        !read_u32_be(in, &max_val_u32) ||
        !read_u32_be(in, &hdr_len_u32)) {
        fprintf(stderr, "%s: invalid or truncated compressed header\n",
                input_path);
        goto cleanup;
    }

    unsigned flags = (unsigned)flags_byte;
    int is_raw = (flags & FLAG_IS_RAW) != 0;
    int is_ppm = (flags & FLAG_IS_PPM) != 0;
    int big_endian = (flags & FLAG_BIG_ENDIAN) != 0;
    int use_rct = (flags & FLAG_USE_RCT) != 0;
    int storage_bits = bits_byte;

    if ((storage_bits != 8 && storage_bits != 16) ||
        rows_u32 == 0 || cols_u32 == 0 ||
        max_val_u32 == 0 || max_val_u32 > 65535) {
        fprintf(stderr, "%s: invalid header parameters\n", input_path);
        goto cleanup;
    }

    if (hdr_len_u32 > 0) {
        orig_header = malloc(hdr_len_u32);
        if (orig_header == NULL) {
            fprintf(stderr, "%s: out of memory\n", input_path);
            goto cleanup;
        }
        if (fread(orig_header, 1, hdr_len_u32, in) != hdr_len_u32) {
            fprintf(stderr, "%s: truncated embedded PNM header\n", input_path);
            goto cleanup;
        }
    }

    size_t rows = rows_u32;
    size_t cols = cols_u32;
    size_t channel_count = is_ppm ? 3 : 1;
    if (cols > SIZE_MAX / (channel_count * sizeof(int32_t))) {
        fprintf(stderr, "%s: image dimensions are too large\n", input_path);
        goto cleanup;
    }

    int two_bytes = (storage_bits == 16);
    size_t row_bytes = cols * channel_count * (two_bytes ? 2u : 1u);

    raw_buf = malloc(row_bytes);
    states = malloc(channel_count * sizeof(LOCO_STATE));
    if (raw_buf == NULL || states == NULL) {
        fprintf(stderr, "%s: out of memory\n", input_path);
        goto cleanup;
    }
    for (size_t c = 0; c < channel_count; c++) {
        pix_row[c] = malloc(cols * sizeof(uint16_t));
        cur_row[c] = malloc(cols * sizeof(int32_t));
        prev_row[c] = malloc(cols * sizeof(int32_t));
        if (pix_row[c] == NULL || cur_row[c] == NULL || prev_row[c] == NULL) {
            fprintf(stderr, "%s: out of memory\n", input_path);
            goto cleanup;
        }
    }

    out = fopen(output_path, "wb");
    if (out == NULL) {
        perror(output_path);
        goto cleanup;
    }

    if (!is_raw) {
        if (hdr_len_u32 > 0) {
            if (fwrite(orig_header, 1, hdr_len_u32, out) != hdr_len_u32) {
                fprintf(stderr, "%s: failed to write PNM header\n",
                        output_path);
                goto cleanup;
            }
        } else {
            if (fprintf(out, "%s\n%zu %zu\n%u\n", is_ppm ? "P6" : "P5",
                        cols, rows, max_val_u32) <= 0) {
                fprintf(stderr, "%s: failed to write PNM header\n",
                        output_path);
                goto cleanup;
            }
        }
    }

    int32_t mv = (int32_t)max_val_u32;
    for (size_t c = 0; c < channel_count; c++) {
        int32_t min_v = (is_ppm && use_rct && c > 0) ? -mv : 0;
        loco_state_init(&states[c], min_v, mv);
    }

    BIT_READER br;
    br_init(&br, in);

    int sample_be = is_raw ? big_endian : 1;
    for (size_t row = 0; row < rows; row++) {
        for (size_t c = 0; c < channel_count; c++) {
            const int32_t *prev = (row > 0) ? prev_row[c] : NULL;
            if (!loco_decode_row(&br, &states[c], cur_row[c], prev, cols)) {
                fprintf(stderr, "%s: corrupted bitstream at row %zu\n",
                        input_path, row);
                goto cleanup;
            }
        }

        if (is_ppm && use_rct) {
            rct_inverse(cur_row[0], cur_row[1], cur_row[2],
                        pix_row[0], pix_row[1], pix_row[2], cols);
        } else {
            for (size_t c = 0; c < channel_count; c++) {
                for (size_t col = 0; col < cols; col++) {
                    pix_row[c][col] = (uint16_t)cur_row[c][col];
                }
            }
        }

        if (!write_row_samples(out, raw_buf, row_bytes, pix_row, cols,
                               channel_count, two_bytes, sample_be)) {
            fprintf(stderr, "%s: failed to write output row %zu\n",
                    output_path, row);
            goto cleanup;
        }

        for (size_t c = 0; c < channel_count; c++) {
            int32_t *tmp = prev_row[c];
            prev_row[c] = cur_row[c];
            cur_row[c] = tmp;
        }
    }

    if (fclose(out) != 0) {
        out = NULL;
        fprintf(stderr, "%s: failed to finalize output\n", output_path);
        goto cleanup;
    }
    out = NULL;
    result = 0;

cleanup:
    if (out != NULL) {
        fclose(out);
    }
    fclose(in);
    free(orig_header);
    free(raw_buf);
    free(states);
    for (size_t c = 0; c < 3; c++) {
        free(pix_row[c]);
        free(cur_row[c]);
        free(prev_row[c]);
    }
    return result;
}
