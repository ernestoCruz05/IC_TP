#include "haar_transform.h"
#include "img_hist_io.h"
#include "lossy_codec.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *program)
{
    fprintf(stderr,
            "Usage: %s [-q 1-100] [-levels 1-3] input.pgm|input.ppm compressed\n"
            "       %s [-q 1-100] [-levels 1-3] -rows N -cols N "
            "[-bpp 8|-bpp 16 -be|-le] input.raw compressed\n",
            program, program);
}

int main(int argc, char **argv)
{
    size_t rows = 0, columns = 0, bits = 8, quality = 50, levels = 2;
    int rows_set = 0, columns_set = 0, bits_set = 0, endian_set = 0;
    int big_endian = 0, quality_set = 0, levels_set = 0;
    const char *input_path = NULL, *output_path = NULL;

    for (int i = 1; i < argc; i++) {
        size_t *target = NULL;
        int *seen = NULL;
        if (strcmp(argv[i], "-rows") == 0) {
            target = &rows; seen = &rows_set;
        } else if (strcmp(argv[i], "-cols") == 0) {
            target = &columns; seen = &columns_set;
        } else if (strcmp(argv[i], "-bpp") == 0) {
            target = &bits; seen = &bits_set;
        } else if (strcmp(argv[i], "-q") == 0) {
            target = &quality; seen = &quality_set;
        } else if (strcmp(argv[i], "-levels") == 0) {
            target = &levels; seen = &levels_set;
        }
        if (target != NULL) {
            const char *option = argv[i];
            if (i + 1 >= argc || *seen) {
                fprintf(stderr, "%s: invalid or repeated %s value\n",
                        argv[0], option);
                return 2;
            }
            if (!parse_positive_argument(argv[i + 1], target)) {
                fprintf(stderr, "%s: invalid or repeated %s value\n",
                        argv[0], option);
                return 2;
            }
            i++;
            *seen = 1;
        } else if (strcmp(argv[i], "-be") == 0 || strcmp(argv[i], "-le") == 0) {
            if (endian_set) {
                fprintf(stderr, "%s: repeated -be/-le option\n", argv[0]);
                return 2;
            }
            big_endian = strcmp(argv[i], "-be") == 0;
            endian_set = 1;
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

    int is_raw = rows_set || columns_set || bits_set || endian_set;
    if (input_path == NULL || output_path == NULL || quality < 1 ||
        quality > 100 || levels < 1 || levels > 3 ||
        (is_raw && (!rows_set || !columns_set || (bits != 8 && bits != 16) ||
                    (bits == 16 && !endian_set) ||
                    (bits == 8 && endian_set))) ||
        (!is_raw && endian_set) || strcmp(input_path, output_path) == 0) {
        usage(argv[0]);
        return 2;
    }

    IMAGE image = {0};
    if (!img_load(input_path, is_raw, rows, columns, bits, big_endian, &image))
        return 1;
    if (image.rows > UINT32_MAX || image.columns > UINT32_MAX ||
        image.rows > SIZE_MAX / image.columns ||
        image.rows * image.columns > UINT32_MAX) {
        fprintf(stderr, "%s: image dimensions exceed codec limits\n", input_path);
        img_free(&image);
        return 1;
    }

    size_t count = image.rows * image.columns;
    if (count > SIZE_MAX / sizeof(double)) {
        fprintf(stderr, "%s: image is too large\n", input_path);
        img_free(&image);
        return 1;
    }
    uint8_t storage_bits = (uint8_t)(is_raw ? bits :
                                     (image.max_value > 255 ? 16 : 8));
    LOSSY_HEADER header = {
        .flags = (uint8_t)((is_raw ? LOSSY_FLAG_RAW : 0) |
                           (image.is_ppm ? LOSSY_FLAG_PPM : 0) |
                           (is_raw && big_endian ? LOSSY_FLAG_BIG_ENDIAN : 0)),
        .storage_bits = storage_bits,
        .levels = (uint8_t)levels,
        .quality = (uint8_t)quality,
        .rows = (uint32_t)image.rows,
        .columns = (uint32_t)image.columns,
        .max_value = (uint32_t)image.max_value,
    };

    FILE *output = fopen(output_path, "wb");
    if (output == NULL) {
        perror(output_path);
        img_free(&image);
        return 1;
    }
    int ok = lossy_write_header(output, &header);
    double *coefficients = malloc(count * sizeof(*coefficients));
    if (coefficients == NULL) ok = 0;
    for (size_t channel = 0; ok && channel < image.channel_count; channel++) {
        // Cada canal é transformado e codificado de forma independente.
        for (size_t i = 0; i < count; i++)
            coefficients[i] = image.pixels[channel][i];
        ok = haar2d_forward(coefficients, image.rows, image.columns,
                            (unsigned)levels) &&
             lossy_encode_channel(output, coefficients, count,
                                  (uint32_t)image.max_value,
                                  (uint8_t)quality);
    }
    free(coefficients);
    if (fclose(output) != 0) ok = 0;
    if (!ok) {
        fprintf(stderr, "%s: lossy encoding failed\n", output_path);
        remove(output_path);
        img_free(&image);
        return 1;
    }
    printf("Encoded %s: %zu x %zu, %s, %zu channel(s), q=%zu, Haar levels=%zu\n",
           input_path, image.columns, image.rows,
           is_raw ? (bits == 8 ? "RAW 8-bit" : "RAW 16-bit") :
                    (image.is_ppm ? "PPM" : "PGM"),
           image.channel_count, quality, levels);
    img_free(&image);
    return 0;
}
