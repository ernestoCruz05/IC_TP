#include "img_hist_io.h"
#include "lossy_codec.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int valid_header(const LOSSY_HEADER *header)
{
    int raw = (header->flags & LOSSY_FLAG_RAW) != 0;
    int ppm = (header->flags & LOSSY_FLAG_PPM) != 0;
    int use_dct = (header->flags & LOSSY_FLAG_DCT) != 0;
    int use_hybrid = (header->flags & LOSSY_FLAG_HYBRID) != 0;
    if ((header->flags & ~(LOSSY_FLAG_RAW | LOSSY_FLAG_PPM |
                           LOSSY_FLAG_BIG_ENDIAN | LOSSY_FLAG_DCT |
                           LOSSY_FLAG_HYBRID)) != 0 ||
        (use_dct && use_hybrid) ||
        (raw && ppm) || (header->storage_bits != 8 &&
                         header->storage_bits != 16) ||
        (use_dct ? header->levels != 0
                 : (header->levels < 1 || header->levels > 3)) ||
        header->quality < 1 || header->quality > 100 ||
        header->rows == 0 || header->columns == 0 ||
        header->max_value == 0 || header->max_value > 65535 ||
        (raw && header->max_value !=
                    (header->storage_bits == 8 ? 255u : 65535u)) ||
        (!raw && ((header->max_value > 255) !=
                  (header->storage_bits == 16))) ||
        (!raw && (header->flags & LOSSY_FLAG_BIG_ENDIAN)) ||
        (raw && header->storage_bits == 8 &&
         (header->flags & LOSSY_FLAG_BIG_ENDIAN))) return 0;
    return 1;
}

static int write_image(FILE *output, const IMAGE *image,
                       const LOSSY_HEADER *header)
{
    int raw = (header->flags & LOSSY_FLAG_RAW) != 0;
    int big_endian = (header->flags & LOSSY_FLAG_BIG_ENDIAN) != 0;
    int two_bytes = header->storage_bits == 16;
    // Escreve o cabeçalho PGM ou PPM quando a saída não é RAW
    if (!raw && fprintf(output, "%s\n%zu %zu\n%u\n",
                        image->is_ppm ? "P6" : "P5", image->columns,
                        image->rows, header->max_value) <= 0) return 0;

    size_t count = image->rows * image->columns;
    for (size_t i = 0; i < count; i++) {
        for (size_t channel = 0; channel < image->channel_count; channel++) {
            uint16_t value = image->pixels[channel][i];
            if (!two_bytes) {
                if (fputc(value & 0xffu, output) == EOF) return 0;
            } else if (raw && !big_endian) {
                if (fputc(value & 0xffu, output) == EOF ||
                    fputc(value >> 8, output) == EOF) return 0;
            } else {
                if (fputc(value >> 8, output) == EOF ||
                    fputc(value & 0xffu, output) == EOF) return 0;
            }
        }
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s compressed_file output.pgm|output.ppm|output.raw\n",
                argv[0]);
        return 2;
    }
    if (strcmp(argv[1], argv[2]) == 0) {
        fprintf(stderr, "%s: input and output must be different files\n", argv[0]);
        return 2;
    }

    FILE *input = fopen(argv[1], "rb");
    if (input == NULL) { perror(argv[1]); return 1; }
    LOSSY_HEADER header;
    if (!lossy_read_header(input, &header) || !valid_header(&header) ||
        header.rows > SIZE_MAX / header.columns ||
        (size_t)header.rows * header.columns > UINT32_MAX) {
        fprintf(stderr, "%s: invalid or unsupported lossy header\n", argv[1]);
        fclose(input);
        return 1;
    }

    IMAGE image = {0};
    image.is_ppm = (header.flags & LOSSY_FLAG_PPM) != 0;
    image.channel_count = image.is_ppm ? 3 : 1;
    image.rows = header.rows;
    image.columns = header.columns;
    image.max_value = header.max_value;
    size_t count = image.rows * image.columns;
    if (count > SIZE_MAX / sizeof(uint16_t)) {
        fprintf(stderr, "%s: image dimensions are too large\n", argv[1]);
        fclose(input);
        return 1;
    }
    // Reserva uma matriz de pixels para cada canal
    for (size_t channel = 0; channel < image.channel_count; channel++) {
        image.pixels[channel] = malloc(count * sizeof(uint16_t));
        if (image.pixels[channel] == NULL) {
            fprintf(stderr, "%s: not enough memory for decoded image\n", argv[1]);
            img_free(&image);
            fclose(input);
            return 1;
        }
    }

    int ok = 1;
    // Escolhe as transformadas inversas indicadas no cabeçalho
    int use_hybrid = (header.flags & LOSSY_FLAG_HYBRID) != 0;
    int use_dct = (header.flags & (LOSSY_FLAG_DCT | LOSSY_FLAG_HYBRID)) != 0;
    int use_haar = !use_dct || use_hybrid;
    for (size_t channel = 0; ok && channel < image.channel_count; channel++)
        ok = lossy_decode_channel(input, image.pixels[channel], image.rows,
                                  image.columns, header.max_value,
                                  header.quality, header.levels, use_dct,
                                  use_haar);
    if (ok && (fgetc(input) != EOF || ferror(input))) ok = 0;
    fclose(input);
    if (!ok) {
        fprintf(stderr, "%s: truncated or invalid channel payload\n", argv[1]);
        img_free(&image);
        return 1;
    }

    FILE *output = fopen(argv[2], "wb");
    if (output == NULL) {
        perror(argv[2]);
        img_free(&image);
        return 1;
    }
    ok = write_image(output, &image, &header);
    if (fclose(output) != 0) ok = 0;
    if (!ok) {
        fprintf(stderr, "%s: failed to write reconstructed image\n", argv[2]);
        remove(argv[2]);
        img_free(&image);
        return 1;
    }
    printf("Decoded %s: %zu x %zu, q=%u, %s",
           argv[1], image.columns, image.rows, header.quality,
           use_dct ? (use_hybrid ? "Haar+DCT 8x8" : "DCT 8x8") : "Haar");
    if (use_haar) printf(" levels=%u", header.levels);
    putchar('\n');
    img_free(&image);
    return 0;
}
