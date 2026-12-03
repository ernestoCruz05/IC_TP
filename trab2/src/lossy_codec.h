#ifndef LOSSY_CODEC_H
#define LOSSY_CODEC_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define LOSSY_FLAG_RAW 0x01u
#define LOSSY_FLAG_PPM 0x02u
#define LOSSY_FLAG_BIG_ENDIAN 0x04u
#define LOSSY_FLAG_DCT 0x08u
#define LOSSY_FLAG_HYBRID 0x10u

typedef struct {
    uint8_t flags;
    uint8_t storage_bits;
    uint8_t levels;
    uint8_t quality;
    uint32_t rows;
    uint32_t columns;
    uint32_t max_value;
} LOSSY_HEADER;

double lossy_quantization_step(uint32_t max_value, uint8_t quality);
int lossy_write_header(FILE *file, const LOSSY_HEADER *header);
int lossy_read_header(FILE *file, LOSSY_HEADER *header);
int lossy_encode_channel(FILE *output, const double *coefficients,
                         size_t count, uint32_t max_value, uint8_t quality);
// use_dct e use_haar indicam quais inversas aplicar e em que sequência
int lossy_decode_channel(FILE *input, uint16_t *pixels, size_t rows,
                         size_t columns, uint32_t max_value,
                         uint8_t quality, uint8_t levels, int use_dct,
                         int use_haar);

#endif
