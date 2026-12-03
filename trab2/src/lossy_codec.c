#include "lossy_codec.h"

#include "bitstream.h"
#include "dct_transform.h"
#include "haar_transform.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RICE_K_MAX 31u
#define COPY_BUFFER_SIZE 65536u

static int write_u32_be(FILE *file, uint32_t value)
{
    uint8_t bytes[4] = {
        (uint8_t)(value >> 24), (uint8_t)(value >> 16),
        (uint8_t)(value >> 8), (uint8_t)value
    };
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static int read_u32_be(FILE *file, uint32_t *value)
{
    uint8_t bytes[4];
    if (fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes)) return 0;
    *value = ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
             ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
    return 1;
}

static int write_u64_be(FILE *file, uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8) {
        if (fputc((int)(value >> shift) & 0xff, file) == EOF) return 0;
    }
    return 1;
}

static int read_u64_be(FILE *file, uint64_t *value)
{
    uint64_t result = 0;
    for (int i = 0; i < 8; i++) {
        int byte = fgetc(file);
        if (byte == EOF) return 0;
        result = (result << 8) | (uint8_t)byte;
    }
    *value = result;
    return 1;
}

double lossy_quantization_step(uint32_t max_value, uint8_t quality)
{
    return ((double)max_value / 255.0) *
           0.5 * pow(8.0, (100.0 - (double)quality) / 99.0);
}

int lossy_write_header(FILE *file, const LOSSY_HEADER *header)
{
    return fwrite("IL03", 1, 4, file) == 4 &&
           fputc(header->flags, file) != EOF &&
           fputc(header->storage_bits, file) != EOF &&
           fputc(header->levels, file) != EOF &&
           fputc(header->quality, file) != EOF &&
           write_u32_be(file, header->rows) &&
           write_u32_be(file, header->columns) &&
           write_u32_be(file, header->max_value);
}

int lossy_read_header(FILE *file, LOSSY_HEADER *header)
{
    char magic[4];
    int flags, storage_bits, levels, quality;
    if (fread(magic, 1, 4, file) != 4 || magic[0] != 'I' ||
        magic[1] != 'L' || magic[2] != '0' || magic[3] != '3' ||
        (flags = fgetc(file)) == EOF ||
        (storage_bits = fgetc(file)) == EOF ||
        (levels = fgetc(file)) == EOF || (quality = fgetc(file)) == EOF ||
        !read_u32_be(file, &header->rows) ||
        !read_u32_be(file, &header->columns) ||
        !read_u32_be(file, &header->max_value)) return 0;
    header->flags = (uint8_t)flags;
    header->storage_bits = (uint8_t)storage_bits;
    header->levels = (uint8_t)levels;
    header->quality = (uint8_t)quality;
    return 1;
}

static uint32_t zigzag(int32_t value)
{
    // Mapeia inteiros com sinal para valores sem sinal usados pelo Rice
    return value >= 0 ? (uint32_t)value * 2u
                      : (uint32_t)(-(value + 1)) * 2u + 1u;
}

static uint64_t rice_item_cost(uint32_t value, unsigned k)
{
    return (uint64_t)(value >> k) + 1u + k;
}

static void add_cost(uint64_t costs[RICE_K_MAX + 1], uint32_t value)
{
    for (unsigned k = 0; k <= RICE_K_MAX; k++) {
        uint64_t item = rice_item_cost(value, k);
        costs[k] = UINT64_MAX - costs[k] < item ? UINT64_MAX : costs[k] + item;
    }
}

static unsigned minimum_cost_k(const uint64_t costs[RICE_K_MAX + 1])
{
    unsigned best = 0;
    for (unsigned k = 1; k <= RICE_K_MAX; k++)
        if (costs[k] < costs[best]) best = k;
    return best;
}

static void choose_parameters(const int32_t *values, size_t count,
                              unsigned *run_k, unsigned *value_k)
{
    uint64_t run_costs[RICE_K_MAX + 1] = {0};
    uint64_t value_costs[RICE_K_MAX + 1] = {0};
    uint32_t run = 0;
    int found_value = 0;
    for (size_t i = 0; i < count; i++) {
        if (values[i] == 0) {
            run++;
        } else {
            add_cost(run_costs, run);
            add_cost(value_costs, zigzag(values[i]));
            run = 0;
            found_value = 1;
        }
    }
    if (run != 0 || !found_value) add_cost(run_costs, run);
    *run_k = minimum_cost_k(run_costs);
    *value_k = minimum_cost_k(value_costs);
}

static int write_rice(BIT_WRITER *writer, uint32_t value, unsigned k)
{
    // Rice guarda o quociente em unário e os k bits do resto
    uint32_t quotient = value >> k;
    uint32_t remainder = k == 0 ? 0 : value & ((UINT32_C(1) << k) - 1u);
    return bw_write_unary(writer, quotient) &&
           bw_write_bits(writer, remainder, (int)k);
}

static int read_rice(BIT_READER *reader, unsigned k, uint32_t *value)
{
    uint32_t quotient, remainder;
    if (!br_read_unary(reader, UINT32_MAX, &quotient) ||
        !br_read_bits(reader, (int)k, &remainder)) return 0;
    uint64_t decoded = ((uint64_t)quotient << k) | remainder;
    if (decoded > UINT32_MAX) return 0;
    *value = (uint32_t)decoded;
    return 1;
}

static int copy_bytes(FILE *input, FILE *output, uint64_t count)
{
    uint8_t buffer[COPY_BUFFER_SIZE];
    while (count > 0) {
        size_t chunk = count > sizeof(buffer) ? sizeof(buffer) : (size_t)count;
        if (fread(buffer, 1, chunk, input) != chunk ||
            fwrite(buffer, 1, chunk, output) != chunk) return 0;
        count -= chunk;
    }
    return 1;
}

int lossy_encode_channel(FILE *output, const double *coefficients,
                         size_t count, uint32_t max_value, uint8_t quality)
{
    if (count == 0 || count > UINT32_MAX ||
        count > SIZE_MAX / sizeof(int32_t)) return 0;
    int32_t *quantized = malloc(count * sizeof(*quantized));
    if (quantized == NULL) return 0;
    double step = lossy_quantization_step(max_value, quality);
    // O arredondamento dos coeficientes é a etapa com perdas
    for (size_t i = 0; i < count; i++) {
        double value = round(coefficients[i] / step);
        if (value < INT32_MIN || value > INT32_MAX) {
            free(quantized);
            return 0;
        }
        quantized[i] = (int32_t)value;
    }

    unsigned run_k, value_k;
    choose_parameters(quantized, count, &run_k, &value_k);
    FILE *payload = tmpfile();
    if (payload == NULL) { free(quantized); return 0; }
    BIT_WRITER writer;
    bw_init(&writer, payload);
    int ok = bw_write_bits(&writer, run_k, 5) &&
             bw_write_bits(&writer, value_k, 5);
    uint32_t run = 0;
    int found_value = 0;
    // Cada valor dif de 0 (nao nulo) é precedido pela contagem de zeros acumulada
    for (size_t i = 0; ok && i < count; i++) {
        if (quantized[i] == 0) {
            run++;
        } else {
            ok = write_rice(&writer, run, run_k) &&
                 write_rice(&writer, zigzag(quantized[i]), value_k);
            run = 0;
            found_value = 1;
        }
    }
    // Guarda também zeros finais e se tudo for zero guarda a sequência toda
    if (ok && (run != 0 || !found_value))
        ok = write_rice(&writer, run, run_k);
    free(quantized);
    if (!ok || !bw_flush(&writer) || fflush(payload) != 0) {
        fclose(payload);
        return 0;
    }
    long payload_size = ftell(payload);
    if (payload_size < 0 || fseek(payload, 0, SEEK_SET) != 0 ||
        !write_u64_be(output, (uint64_t)payload_size) ||
        !copy_bytes(payload, output, (uint64_t)payload_size)) {
        fclose(payload);
        return 0;
    }
    fclose(payload);
    return 1;
}

int lossy_decode_channel(FILE *input, uint16_t *pixels, size_t rows,
                         size_t columns, uint32_t max_value,
                         uint8_t quality, uint8_t levels, int use_dct,
                         int use_haar)
{
    if (rows == 0 || columns == 0 || rows > SIZE_MAX / columns) return 0;
    size_t padded_rows = rows, padded_columns = columns;
    // Lê a quantidade de coeficientes (incluindo o preenchimento da DCT)
    if (use_dct && !dct_padded_dimensions(rows, columns,
                                          &padded_rows, &padded_columns))
        return 0;
    size_t count = padded_rows * padded_columns;
    if (count > UINT32_MAX || count > SIZE_MAX / sizeof(double)) return 0;
    uint64_t payload_size;
    if (!read_u64_be(input, &payload_size) || payload_size > SIZE_MAX) return 0;
    FILE *payload = tmpfile();
    if (payload == NULL) return 0;
    if (!copy_bytes(input, payload, payload_size) ||
        fseek(payload, 0, SEEK_SET) != 0) {
        fclose(payload);
        return 0;
    }

    BIT_READER reader;
    br_init(&reader, payload);
    uint32_t run_k, value_k;
    int ok = br_read_bits(&reader, 5, &run_k) &&
             br_read_bits(&reader, 5, &value_k);
    if (!ok || run_k > RICE_K_MAX || value_k > RICE_K_MAX) {
        fclose(payload);
        return 0;
    }
    double *coefficients = calloc(count, sizeof(*coefficients));
    if (coefficients == NULL) { fclose(payload); return 0; }
    size_t position = 0;
    while (ok && position < count) {
        uint32_t run;
        // Expande a sequência de zeros antes de ler o prox valor
        ok = read_rice(&reader, run_k, &run);
        if (!ok || run > count - position) { ok = 0; break; }
        position += run;
        if (position == count) break;
        uint32_t mapped;
        ok = read_rice(&reader, value_k, &mapped);
        if (!ok || mapped == 0) { ok = 0; break; }
        int32_t value = (mapped & 1u)
                            ? -(int32_t)(mapped / 2u) - 1
                            : (int32_t)(mapped / 2u);
        coefficients[position++] = (double)value *
                                   lossy_quantization_step(max_value, quality);
    }
    fclose(payload);
    if (ok && position != count) ok = 0;
    if (ok && use_dct)
        ok = dct_blocks_inverse(coefficients, padded_rows, padded_columns);
    if (ok && use_dct && (padded_rows != rows || padded_columns != columns)) {
        // Remove o preenchimento DCT antes da inversa Haar
        for (size_t row = 0; row < rows; row++)
            memmove(coefficients + row * columns,
                    coefficients + row * padded_columns,
                    columns * sizeof(*coefficients));
    }
    if (ok && use_haar)
        ok = haar2d_inverse(coefficients, rows, columns, levels);
    if (ok) {
        for (size_t row = 0; row < rows; row++) {
            for (size_t col = 0; col < columns; col++) {
                double value = round(coefficients[row * columns + col]);
                if (value < 0.0) value = 0.0;
                if (value > max_value) value = max_value;
                pixels[row * columns + col] = (uint16_t)value;
            }
        }
    }
    free(coefficients);
    return ok;
}
