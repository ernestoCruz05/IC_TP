#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bitstream.h"
#include "img_hist_io.h"
#include "lossless_codec.h"

#define FLAG_IS_RAW     (1u << 0)
#define FLAG_IS_PPM     (1u << 1)
#define FLAG_BIG_ENDIAN (1u << 2)
#define FLAG_USE_RCT    (1u << 3)

static int write_u32_be(FILE *file, uint32_t value)
{
    uint8_t b[4];
    b[0] = (uint8_t)((value >> 24) & 0xffu);
    b[1] = (uint8_t)((value >> 16) & 0xffu);
    b[2] = (uint8_t)((value >> 8) & 0xffu);
    b[3] = (uint8_t)(value & 0xffu);
    return fwrite(b, 1, 4, file) == 4;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [-no-rct] input.pgm|input.ppm compressed_file\n"
            "       %s -rows N -cols N [-bpp 8] input.raw compressed_file\n"
            "       %s -rows N -cols N -bpp 16 -be|-le input.raw "
            "compressed_file\n",
            prog, prog, prog);
}

static int read_row_samples(FILE *in, uint8_t *raw_buf, size_t row_bytes,
                            uint16_t *pix_row[3], size_t cols,
                            size_t channel_count, int two_bytes,
                            int big_endian, size_t max_value, int check_max)
{
    if (fread(raw_buf, 1, row_bytes, in) != row_bytes) {
        return 0;
    }

    size_t pos = 0;
    for (size_t col = 0; col < cols; col++) {
        for (size_t c = 0; c < channel_count; c++) {
            uint16_t sample;
            if (!two_bytes) {
                sample = raw_buf[pos++];
            } else if (big_endian) {
                sample = (uint16_t)(((uint16_t)raw_buf[pos] << 8) |
                                    (uint16_t)raw_buf[pos + 1]);
                pos += 2;
            } else {
                sample = (uint16_t)((uint16_t)raw_buf[pos] |
                                    ((uint16_t)raw_buf[pos + 1] << 8));
                pos += 2;
            }
            if (check_max && sample > max_value) {
                return 0;
            }
            pix_row[c][col] = sample;
        }
    }
    return 1;
}

int main(int argc, char **argv)
{
    int rows_set = 0;
    int cols_set = 0;
    int bpp_set = 0;
    int endian_set = 0;
    int big_endian = 0;
    int use_rct = 1;
    size_t raw_rows = 0;
    size_t raw_cols = 0;
    size_t raw_bpp = 8;
    const char *input_path = NULL;
    const char *output_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-rows") == 0 && i + 1 < argc) {
            if (rows_set || !parse_positive_argument(argv[++i], &raw_rows)) {
                fprintf(stderr, "%s: invalid or repeated -rows value\n",
                        argv[0]);
                return 2;
            }
            rows_set = 1;
        } else if (strcmp(argv[i], "-cols") == 0 && i + 1 < argc) {
            if (cols_set || !parse_positive_argument(argv[++i], &raw_cols)) {
                fprintf(stderr, "%s: invalid or repeated -cols value\n",
                        argv[0]);
                return 2;
            }
            cols_set = 1;
        } else if (strcmp(argv[i], "-bpp") == 0 && i + 1 < argc) {
            if (bpp_set || !parse_positive_argument(argv[++i], &raw_bpp)) {
                fprintf(stderr, "%s: invalid or repeated -bpp value\n",
                        argv[0]);
                return 2;
            }
            bpp_set = 1;
        } else if (strcmp(argv[i], "-be") == 0 || strcmp(argv[i], "-le") == 0) {
            if (endian_set) {
                fprintf(stderr, "%s: repeated -be/-le option\n", argv[0]);
                return 2;
            }
            big_endian = strcmp(argv[i], "-be") == 0;
            endian_set = 1;
        } else if (strcmp(argv[i], "-no-rct") == 0) {
            use_rct = 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "%s: unknown or incomplete option '%s'\n",
                    argv[0], argv[i]);
            return 2;
        } else if (input_path == NULL) {
            input_path = argv[i];
        } else if (output_path == NULL) {
            output_path = argv[i];
        } else {
            fprintf(stderr, "%s: too many file arguments\n", argv[0]);
            return 2;
        }
    }

    int is_raw = rows_set || cols_set || bpp_set || endian_set;
    if (input_path == NULL || output_path == NULL ||
        (is_raw && (!rows_set || !cols_set ||
                    (raw_bpp != 8 && raw_bpp != 16) ||
                    (raw_bpp == 16 && !endian_set) ||
                    (raw_bpp == 8 && endian_set)))) {
        print_usage(argv[0]);
        return 2;
    }

    if (strcmp(input_path, output_path) == 0) {
        fprintf(stderr, "%s: input and output must be different files\n",
                argv[0]);
        return 2;
    }

    int result = 1;
    FILE *in = fopen(input_path, "rb");
    FILE *out = NULL;
    uint8_t *orig_header = NULL;
    size_t orig_header_len = 0;
    uint8_t *raw_buf = NULL;
    uint16_t *pix_row[3] = {NULL, NULL, NULL};
    int32_t *cur_row[3] = {NULL, NULL, NULL};
    int32_t *prev_row[3] = {NULL, NULL, NULL};
    LOCO_STATE *states = NULL;

    if (in == NULL) {
        perror(input_path);
        return 1;
    }

    int is_ppm = 0;
    size_t channel_count = 1;
    size_t cols = is_raw ? raw_cols : 0;
    size_t rows = is_raw ? raw_rows : 0;
    size_t max_value = is_raw ? (raw_bpp == 8 ? 255 : 65535) : 0;

    if (!is_raw) {
        char magic[TOKEN_CAPACITY];
        if (!read_pnm_token(in, magic) ||
            (strcmp(magic, "P5") != 0 && strcmp(magic, "P6") != 0) ||
            !parse_positive_integer(in, &cols) ||
            !parse_positive_integer(in, &rows) ||
            !parse_positive_integer(in, &max_value)) {
            fprintf(stderr, "%s: invalid or unsupported PGM/PPM header\n",
                    input_path);
            goto cleanup;
        }
        is_ppm = strcmp(magic, "P6") == 0;
        channel_count = is_ppm ? 3 : 1;
        if (max_value > 65535) {
            fprintf(stderr, "%s: Maxval above 65535 is not supported\n",
                    input_path);
            goto cleanup;
        }

        long header_end = ftell(in);
        if (header_end <= 0 || (uint64_t)header_end > UINT32_MAX) {
            fprintf(stderr, "%s: failed to determine PNM header size\n",
                    input_path);
            goto cleanup;
        }
        orig_header_len = (size_t)header_end;
        orig_header = malloc(orig_header_len);
        if (orig_header == NULL) {
            fprintf(stderr, "%s: out of memory\n", input_path);
            goto cleanup;
        }
        if (fseek(in, 0, SEEK_SET) != 0 ||
            fread(orig_header, 1, orig_header_len, in) != orig_header_len) {
            fprintf(stderr, "%s: failed to copy PNM header\n", input_path);
            goto cleanup;
        }
    }

    if (rows > UINT32_MAX || cols > UINT32_MAX ||
        cols > SIZE_MAX / (channel_count * sizeof(int32_t))) {
        fprintf(stderr, "%s: image dimensions are too large\n", input_path);
        goto cleanup;
    }

    uint8_t storage_bits = (uint8_t)(is_raw ? raw_bpp : (max_value > 255 ? 16 : 8));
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

    uint8_t flags = 0;
    if (is_raw) flags |= FLAG_IS_RAW;
    if (is_ppm) flags |= FLAG_IS_PPM;
    if (is_raw ? big_endian : 1) flags |= FLAG_BIG_ENDIAN;
    if (is_ppm && use_rct) flags |= FLAG_USE_RCT;

    if (fwrite("IL02", 1, 4, out) != 4 ||
        fputc(flags, out) == EOF ||
        fputc(storage_bits, out) == EOF ||
        !write_u32_be(out, (uint32_t)rows) ||
        !write_u32_be(out, (uint32_t)cols) ||
        !write_u32_be(out, (uint32_t)max_value) ||
        !write_u32_be(out, (uint32_t)orig_header_len) ||
        (orig_header_len > 0 &&
         fwrite(orig_header, 1, orig_header_len, out) != orig_header_len)) {
        fprintf(stderr, "%s: failed to write header\n", output_path);
        goto cleanup;
    }

    int32_t mv = (int32_t)max_value;
    for (size_t c = 0; c < channel_count; c++) {
        int32_t min_v = (is_ppm && use_rct && c > 0) ? -mv : 0;
        loco_state_init(&states[c], min_v, mv);
    }

    BIT_WRITER bw;
    bw_init(&bw, out);

    int sample_be = is_raw ? big_endian : 1;
    for (size_t row = 0; row < rows; row++) {
        if (!read_row_samples(in, raw_buf, row_bytes, pix_row, cols,
                              channel_count, two_bytes, sample_be,
                              max_value, !is_raw)) {
            fprintf(stderr, "%s: invalid or incomplete pixel data at row %zu\n",
                    input_path, row);
            goto cleanup;
        }

        if (is_ppm && use_rct) {
            rct_forward(pix_row[0], pix_row[1], pix_row[2],
                        cur_row[0], cur_row[1], cur_row[2], cols);
        } else {
            for (size_t c = 0; c < channel_count; c++) {
                for (size_t col = 0; col < cols; col++) {
                    cur_row[c][col] = (int32_t)pix_row[c][col];
                }
            }
        }

        for (size_t c = 0; c < channel_count; c++) {
            const int32_t *prev = (row > 0) ? prev_row[c] : NULL;
            if (!loco_encode_row(&bw, &states[c], cur_row[c], prev, cols)) {
                fprintf(stderr, "%s: failed to encode row %zu\n",
                        output_path, row);
                goto cleanup;
            }
            int32_t *tmp = prev_row[c];
            prev_row[c] = cur_row[c];
            cur_row[c] = tmp;
        }
    }

    if (fgetc(in) != EOF || ferror(in)) {
        fprintf(stderr, "%s: excess trailing pixel data\n", input_path);
        goto cleanup;
    }

    if (!bw_flush(&bw) || fclose(out) != 0) {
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
