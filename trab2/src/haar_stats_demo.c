#include "haar_transform.h"
#include "img_hist_io.h"
#include "bitstream.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    double minimum;
    double maximum;
    double mean_absolute;
    double rms;
    double p90_absolute;
    double p99_absolute;
    double zero_percent[6];
} COEFFICIENT_STATS;

static int compare_double(const void *left, const void *right)
{
    double a = *(const double *)left;
    double b = *(const double *)right;
    return (a > b) - (a < b);
}

static void calculate_stats(const double *values, size_t count,
                            COEFFICIENT_STATS *stats)
{
    static const double steps[] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};
    double *absolute = malloc(count * sizeof(*absolute));
    stats->minimum = values[0];
    stats->maximum = values[0];
    double sum_absolute = 0.0;
    double sum_squared = 0.0;
    size_t zero_counts[sizeof(steps) / sizeof(steps[0])] = {0};

    for (size_t i = 0; i < count; i++) {
        double value = values[i];
        double magnitude = fabs(value);
        if (value < stats->minimum) stats->minimum = value;
        if (value > stats->maximum) stats->maximum = value;
        sum_absolute += magnitude;
        sum_squared += value * value;
        absolute[i] = magnitude;
        for (size_t step = 0; step < sizeof(steps) / sizeof(steps[0]); step++) {
            if (round(value / steps[step]) == 0.0) zero_counts[step]++;
        }
    }

    qsort(absolute, count, sizeof(*absolute), compare_double);
    stats->mean_absolute = sum_absolute / (double)count;
    stats->rms = sqrt(sum_squared / (double)count);
    stats->p90_absolute = absolute[(count - 1) * 90 / 100];
    stats->p99_absolute = absolute[(count - 1) * 99 / 100];
    for (size_t step = 0; step < sizeof(steps) / sizeof(steps[0]); step++) {
        stats->zero_percent[step] = 100.0 * (double)zero_counts[step] /
                                    (double)count;
    }
    free(absolute);
}

static void print_stats(const char *name, const double *values, size_t count)
{
    static const double steps[] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};
    COEFFICIENT_STATS stats;
    calculate_stats(values, count, &stats);
    printf("%s: %zu coefficients\n", name, count);
    printf("  min/max: %.4f / %.4f\n", stats.minimum, stats.maximum);
    printf("  mean |c|: %.4f; RMS: %.4f\n", stats.mean_absolute, stats.rms);
    printf("  |c| percentiles 90/99: %.4f / %.4f\n",
           stats.p90_absolute, stats.p99_absolute);
    printf("  quantized to zero by step:");
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        printf(" %.2g:%.1f%%", steps[i], stats.zero_percent[i]);
    }
    putchar('\n');
}

static uint64_t zigzag(int64_t value)
{
    return value >= 0 ? (uint64_t)value * 2
                      : (uint64_t)(-(value + 1)) * 2 + 1;
}

static uint64_t rice_cost(const uint64_t *values, size_t count, unsigned k)
{
    uint64_t cost = 0;
    for (size_t i = 0; i < count; i++) {
        uint64_t item_cost = (values[i] >> k) + 1 + k;
        if (UINT64_MAX - cost < item_cost) return UINT64_MAX;
        cost += item_cost;
    }
    return cost;
}

static unsigned best_rice_parameter(const uint64_t *values, size_t count)
{
    unsigned best_k = 0;
    uint64_t best_cost = UINT64_MAX;
    for (unsigned k = 0; k <= 31; k++) {
        uint64_t cost = rice_cost(values, count, k);
        if (cost < best_cost) {
            best_cost = cost;
            best_k = k;
        }
    }
    return best_k;
}

static int write_rice(BIT_WRITER *writer, uint64_t value, unsigned k)
{
    uint64_t quotient = value >> k;
    if (quotient > UINT32_MAX ||
        !bw_write_unary(writer, (uint32_t)quotient)) return 0;
    uint32_t remainder = k == 0 ? 0 : (uint32_t)(value & ((UINT64_C(1) << k) - 1));
    return bw_write_bits(writer, remainder, (int)k);
}

static int read_rice(BIT_READER *reader, unsigned k, uint64_t *value)
{
    uint32_t quotient;
    uint32_t remainder;
    if (!br_read_unary(reader, UINT32_MAX, &quotient) ||
        !br_read_bits(reader, (int)k, &remainder)) return 0;
    *value = ((uint64_t)quotient << k) | remainder;
    return 1;
}

/* Experimental stream: Rice(zero run), Rice(next signed nonzero), repeat. */
static int encode_decode_coefficients(const int64_t *coefficients, size_t count,
                                      size_t *encoded_bytes)
{
    if (count > UINT32_MAX || count > SIZE_MAX / sizeof(uint64_t)) return 0;
    uint64_t *runs = malloc((count + 1) * sizeof(*runs));
    uint64_t *values = malloc(count * sizeof(*values));
    int64_t *decoded = calloc(count, sizeof(*decoded));
    if (runs == NULL || values == NULL || decoded == NULL) {
        free(runs); free(values); free(decoded);
        return 0;
    }

    size_t run_count = 0;
    size_t value_count = 0;
    uint64_t zero_run = 0;
    for (size_t i = 0; i < count; i++) {
        if (coefficients[i] == 0) {
            zero_run++;
        } else {
            runs[run_count++] = zero_run;
            values[value_count++] = zigzag(coefficients[i]);
            zero_run = 0;
        }
    }
    if (zero_run != 0 || value_count == 0) runs[run_count++] = zero_run;

    unsigned run_k = best_rice_parameter(runs, run_count);
    unsigned value_k = best_rice_parameter(values, value_count);
    FILE *stream = tmpfile();
    if (stream == NULL) {
        free(runs); free(values); free(decoded);
        return 0;
    }

    BIT_WRITER writer;
    bw_init(&writer, stream);
    int ok = bw_write_bits(&writer, run_k, 5) &&
             bw_write_bits(&writer, value_k, 5);
    size_t run_index = 0;
    size_t value_index = 0;
    for (size_t i = 0; ok && i < value_count; i++) {
        ok = write_rice(&writer, runs[run_index++], run_k) &&
             write_rice(&writer, values[value_index++], value_k);
    }
    if (ok && run_index < run_count) {
        ok = write_rice(&writer, runs[run_index], run_k);
    }
    if (!ok || !bw_flush(&writer) || fflush(stream) != 0) {
        fclose(stream); free(runs); free(values); free(decoded);
        return 0;
    }

    long byte_count = ftell(stream);
    if (byte_count < 0 || fseek(stream, 0, SEEK_SET) != 0) {
        fclose(stream); free(runs); free(values); free(decoded);
        return 0;
    }

    BIT_READER reader;
    br_init(&reader, stream);
    uint32_t decoded_run_k;
    uint32_t decoded_value_k;
    ok = br_read_bits(&reader, 5, &decoded_run_k) &&
         br_read_bits(&reader, 5, &decoded_value_k);
    size_t position = 0;
    while (ok && position < count) {
        uint64_t run;
        ok = read_rice(&reader, decoded_run_k, &run);
        if (!ok || run > count - position) { ok = 0; break; }
        position += (size_t)run;
        if (position == count) break;

        uint64_t mapped;
        ok = read_rice(&reader, decoded_value_k, &mapped);
        if (!ok || mapped == 0) { ok = 0; break; }
        decoded[position++] = (mapped & 1)
                                  ? -(int64_t)((mapped + 1) / 2)
                                  : (int64_t)(mapped / 2);
    }
    if (ok && position != count) ok = 0;
    for (size_t i = 0; ok && i < count; i++) {
        if (decoded[i] != coefficients[i]) ok = 0;
    }

    fclose(stream);
    free(runs); free(values); free(decoded);
    if (!ok) return 0;
    *encoded_bytes = (size_t)byte_count;
    return 1;
}

static int encode_decode_rice_coefficients(const int64_t *coefficients,
                                           size_t count,
                                           size_t *encoded_bytes)
{
    if (count > SIZE_MAX / sizeof(uint64_t)) return 0;
    uint64_t *values = malloc(count * sizeof(*values));
    int64_t *decoded = malloc(count * sizeof(*decoded));
    if (values == NULL || decoded == NULL) {
        free(values); free(decoded);
        return 0;
    }
    for (size_t i = 0; i < count; i++) values[i] = zigzag(coefficients[i]);

    unsigned k = best_rice_parameter(values, count);
    FILE *stream = tmpfile();
    if (stream == NULL) { free(values); free(decoded); return 0; }
    BIT_WRITER writer;
    bw_init(&writer, stream);
    int ok = bw_write_bits(&writer, k, 5);
    for (size_t i = 0; ok && i < count; i++)
        ok = write_rice(&writer, values[i], k);
    if (!ok || !bw_flush(&writer) || fflush(stream) != 0) {
        fclose(stream); free(values); free(decoded); return 0;
    }
    long byte_count = ftell(stream);
    if (byte_count < 0 || fseek(stream, 0, SEEK_SET) != 0) {
        fclose(stream); free(values); free(decoded); return 0;
    }

    BIT_READER reader;
    br_init(&reader, stream);
    uint32_t decoded_k;
    ok = br_read_bits(&reader, 5, &decoded_k);
    for (size_t i = 0; ok && i < count; i++) {
        uint64_t mapped;
        ok = read_rice(&reader, decoded_k, &mapped);
        if (!ok) break;
        decoded[i] = (mapped & 1)
                         ? -(int64_t)((mapped + 1) / 2)
                         : (int64_t)(mapped / 2);
        if (decoded[i] != coefficients[i]) ok = 0;
    }
    fclose(stream);
    free(values); free(decoded);
    if (!ok) return 0;
    *encoded_bytes = (size_t)byte_count;
    return 1;
}

static int compare_rice_coding(const double *coefficients, size_t count)
{
    const unsigned q = 50;
    const double step = 0.5 * pow(8.0, (100.0 - q) / 99.0);
    if (count > SIZE_MAX / sizeof(int64_t)) return 0;
    int64_t *quantized = malloc(count * sizeof(*quantized));
    if (quantized == NULL) return 0;
    size_t zeros = 0;
    for (size_t i = 0; i < count; i++) {
        quantized[i] = (int64_t)round(coefficients[i] / step);
        if (quantized[i] == 0) zeros++;
    }
    size_t rice_bytes, rle_rice_bytes;
    int ok = encode_decode_rice_coefficients(quantized, count, &rice_bytes) &&
             encode_decode_coefficients(quantized, count, &rle_rice_bytes);
    free(quantized);
    if (!ok) return 0;
    printf("  q=50, Δ=%.4f, zeros=%.1f%%: Rice %zu B; RLE+Rice %zu B; saved %.1f%%\n",
           step, 100.0 * (double)zeros / (double)count, rice_bytes,
           rle_rice_bytes,
           100.0 * (1.0 - (double)rle_rice_bytes / (double)rice_bytes));
    return 1;
}

static int measure_q50(const double *coefficients,
                       const uint16_t *original_pixels, size_t max_value,
                       size_t rows, size_t columns, unsigned levels)
{
    const double step = 0.5 * pow(8.0, 50.0 / 99.0);
    size_t count = rows * columns;
    if (count > SIZE_MAX / sizeof(int64_t) ||
        count > SIZE_MAX / sizeof(double)) return 0;
    int64_t *quantized = malloc(count * sizeof(*quantized));
    double *reconstructed = malloc(count * sizeof(*reconstructed));
    if (quantized == NULL || reconstructed == NULL) {
        free(quantized); free(reconstructed);
        return 0;
    }
    size_t zeros = 0;
    for (size_t i = 0; i < count; i++) {
        quantized[i] = (int64_t)round(coefficients[i] / step);
        zeros += quantized[i] == 0;
        reconstructed[i] = (double)quantized[i] * step;
    }
    size_t payload_bytes;
    int ok = encode_decode_coefficients(quantized, count, &payload_bytes) &&
             haar2d_inverse(reconstructed, rows, columns, levels);
    free(quantized);
    if (!ok) { free(reconstructed); return 0; }

    double squared_error = 0.0;
    for (size_t i = 0; i < count; i++) {
        double pixel = round(reconstructed[i]);
        if (pixel < 0.0) pixel = 0.0;
        if (pixel > (double)max_value) pixel = (double)max_value;
        double error = (double)original_pixels[i] - pixel;
        squared_error += error * error;
    }
    free(reconstructed);
    double mse = squared_error / (double)count;
    double psnr = mse == 0.0 ? INFINITY
                             : 10.0 * log10((double)max_value * max_value / mse);
    printf("  q=50, Δ=%.4f, zeros=%.1f%%: RLE+Rice %zu B (%.3f bpp), PSNR %.2f dB\n",
           step, 100.0 * (double)zeros / (double)count, payload_bytes,
           (double)payload_bytes * 8.0 / (double)count, psnr);
    return 1;
}

typedef struct {
    double psnr;
    double zero_percent;
    size_t bytes;
} SIMULATION_RESULT;

static int simulate_quantization(const double *source,
                                 const uint16_t *original_pixels,
                                 size_t max_value, size_t rows, size_t columns,
                                 size_t ll_rows, size_t ll_columns,
                                 unsigned levels, double ll_step,
                                 double detail_step,
                                 SIMULATION_RESULT *result)
{
    size_t count = rows * columns;
    int64_t *quantized = malloc(count * sizeof(*quantized));
    double *reconstructed = malloc(count * sizeof(*reconstructed));
    if (quantized == NULL || reconstructed == NULL) {
        free(quantized); free(reconstructed);
        return 0;
    }

    size_t zeros = 0;
    for (size_t row = 0; row < rows; row++) {
        for (size_t column = 0; column < columns; column++) {
            size_t index = row * columns + column;
            double step = row < ll_rows && column < ll_columns
                              ? ll_step : detail_step;
            double rounded = round(source[index] / step);
            if (rounded < (double)INT64_MIN || rounded > (double)INT64_MAX) {
                free(quantized); free(reconstructed);
                return 0;
            }
            quantized[index] = (int64_t)rounded;
            if (quantized[index] == 0) zeros++;
        }
    }
    result->zero_percent = 100.0 * (double)zeros / (double)count;
    if (!encode_decode_coefficients(quantized, count, &result->bytes)) {
        free(quantized); free(reconstructed);
        return 0;
    }

    for (size_t row = 0; row < rows; row++) {
        for (size_t column = 0; column < columns; column++) {
            size_t index = row * columns + column;
            double step = row < ll_rows && column < ll_columns
                              ? ll_step : detail_step;
            reconstructed[index] = (double)quantized[index] * step;
        }
    }
    if (!haar2d_inverse(reconstructed, rows, columns, levels)) {
        free(quantized); free(reconstructed);
        return 0;
    }

    double squared_error = 0.0;
    for (size_t i = 0; i < count; i++) {
        double pixel = round(reconstructed[i]);
        if (pixel < 0.0) pixel = 0.0;
        if (pixel > (double)max_value) pixel = (double)max_value;
        double error = (double)original_pixels[i] - pixel;
        squared_error += error * error;
    }
    free(quantized); free(reconstructed);

    double mse = squared_error / (double)count;
    result->psnr = mse == 0.0 ? INFINITY
                               : 10.0 * log10((double)max_value * max_value / mse);
    return 1;
}

static void compare_quantization(const double *coefficients,
                                 const uint16_t *original_pixels,
                                 size_t max_value, size_t rows, size_t columns,
                                 size_t ll_rows, size_t ll_columns,
                                 unsigned levels)
{
    static const double base_steps[] = {0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0};
    static const struct {
        const char *name;
        double ll_factor;
        double detail_factor;
    } strategies[] = {
        {"uniform", 1.0, 1.0},
        {"mild", 0.75, 1.5},
        {"strong", 0.5, 2.0},
        {"detail x2", 1.0, 2.0},
        {"detail x4", 0.5, 4.0},
    };
    puts("\nExperimental RLE + Rice stream and reconstructed-image results:");
    puts("base Δ | strategy | ΔLL | Δdetail | payload bytes | bpp | PSNR | zero% ");
    for (size_t i = 0; i < sizeof(base_steps) / sizeof(base_steps[0]); i++) {
        for (size_t j = 0; j < sizeof(strategies) / sizeof(strategies[0]); j++) {
            SIMULATION_RESULT result;
            double ll_step = base_steps[i] * strategies[j].ll_factor;
            double detail_step = base_steps[i] * strategies[j].detail_factor;
            if (!simulate_quantization(
                coefficients, original_pixels, max_value, rows, columns,
                ll_rows, ll_columns, levels,
                ll_step, detail_step, &result)) {
                fprintf(stderr, "simulation failed for %s\n", strategies[j].name);
                continue;
            }
            printf("%6.2f | %-9s | %4.2f | %7.2f | %12zu | %4.2f | %5.2f | %5.1f%%\n",
                   base_steps[i], strategies[j].name, ll_step, detail_step,
                   result.bytes, (double)result.bytes * 8.0 /
                                 (double)(rows * columns),
                   result.psnr, result.zero_percent);
        }
    }
}

static int test_rle_edge_cases(void)
{
    static const int64_t all_zero[] = {0, 0, 0, 0, 0, 0, 0, 0};
    static const int64_t no_zero[] = {1, -1, 2, -2, 17, -23};
    static const int64_t trailing_zero[] = {5, -3, 8, 0, 0, 0};
    static const int64_t mixed[] = {0, 0, -1, 2, 0, -4, 0, 3, 0, 0};
    static const struct {
        const char *name;
        const int64_t *values;
        size_t count;
    } cases[] = {
        {"all zeros", all_zero, sizeof(all_zero) / sizeof(all_zero[0])},
        {"no zeros, positive and negative", no_zero,
         sizeof(no_zero) / sizeof(no_zero[0])},
        {"trailing zeros", trailing_zero,
         sizeof(trailing_zero) / sizeof(trailing_zero[0])},
        {"leading, internal and trailing zeros", mixed,
         sizeof(mixed) / sizeof(mixed[0])},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t bytes;
        if (!encode_decode_coefficients(cases[i].values, cases[i].count,
                                        &bytes)) {
            fprintf(stderr, "FAIL: RLE+Rice case '%s'\n", cases[i].name);
            return 0;
        }
        printf("PASS: %-38s (%zu integers, %zu payload bytes)\n",
               cases[i].name, cases[i].count, bytes);
    }
    return 1;
}

static int write_reconstructed_image(const char *path, const IMAGE *image)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        perror(path);
        return 0;
    }
    int ok = fprintf(file, "%s\n%zu %zu\n%zu\n",
                     image->is_ppm ? "P6" : "P5", image->columns,
                     image->rows, image->max_value) > 0;
    size_t pixel_count = image->rows * image->columns;
    for (size_t i = 0; ok && i < pixel_count; i++) {
        for (size_t channel = 0; ok && channel < image->channel_count; channel++) {
            uint16_t value = image->pixels[channel][i];
            if (image->max_value <= 255) {
                ok = fputc(value, file) != EOF;
            } else {
                ok = fputc(value >> 8, file) != EOF &&
                     fputc(value & 0xff, file) != EOF;
            }
        }
    }
    if (fclose(file) != 0) ok = 0;
    if (!ok) fprintf(stderr, "could not write reconstructed image: %s\n", path);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--test-rle-cases") == 0)
        return test_rle_edge_cases() ? 0 : 1;
    int coding_comparison = argc == 4 && strcmp(argv[3], "--compare-rice") == 0;
    int q50_measurement = argc == 4 && strcmp(argv[3], "--measure-q50") == 0;
    int reconstruct = argc == 5 && strcmp(argv[3], "--reconstruct") == 0;
    if ((argc != 3 && !coding_comparison && !q50_measurement && !reconstruct) ||
        (argc == 4 && !coding_comparison && !q50_measurement)) {
        fprintf(stderr, "Usage: %s image.pgm|image.ppm levels(1-3) [--compare-rice|--measure-q50|--reconstruct output.pgm|output.ppm]\n", argv[0]);
        return 2;
    }

    char *end = NULL;
    unsigned long parsed_levels = strtoul(argv[2], &end, 10);
    if (end == argv[2] || *end != '\0' || parsed_levels < 1 || parsed_levels > 3) {
        fprintf(stderr, "levels must be 1, 2, or 3\n");
        return 2;
    }

    IMAGE image = {0};
    if (!img_load(argv[1], 0, 0, 0, 0, 0, &image)) {
        fprintf(stderr, "%s: could not read image\n", argv[1]);
        img_free(&image);
        return 1;
    }

    size_t count = image.rows * image.columns;
    size_t ll_rows = image.rows;
    size_t ll_columns = image.columns;
    for (unsigned level = 0; level < parsed_levels; level++) {
        ll_rows = ll_rows / 2 + ll_rows % 2;
        ll_columns = ll_columns / 2 + ll_columns % 2;
    }
    size_t ll_count = ll_rows * ll_columns;
    size_t detail_count = count - ll_count;

    printf("Image: %s (%zu x %zu), Haar levels: %lu\n",
           argv[1], image.columns, image.rows, parsed_levels);
    for (size_t channel = 0; channel < image.channel_count; channel++) {
        const char *channel_name = image.is_ppm
            ? (channel == 0 ? "Red" : channel == 1 ? "Green" : "Blue")
            : "Grayscale";
        double *coefficients = malloc(count * sizeof(*coefficients));
        double *ll = malloc(ll_count * sizeof(*ll));
        double *details = malloc(detail_count * sizeof(*details));
        if (coefficients == NULL || ll == NULL || details == NULL) {
            fprintf(stderr, "not enough memory for coefficient bands\n");
            free(details); free(ll); free(coefficients);
            img_free(&image);
            return 1;
        }
        for (size_t i = 0; i < count; i++) {
            coefficients[i] = image.pixels[channel][i];
        }
        if (!haar2d_forward(coefficients, image.rows, image.columns,
                            (unsigned)parsed_levels)) {
            fprintf(stderr, "Haar transform failed for %s channel\n", channel_name);
            free(details); free(ll); free(coefficients);
            img_free(&image);
            return 1;
        }

        size_t ll_index = 0;
        size_t detail_index = 0;
        for (size_t row = 0; row < image.rows; row++) {
            for (size_t column = 0; column < image.columns; column++) {
                if (row < ll_rows && column < ll_columns) {
                    ll[ll_index++] = coefficients[row * image.columns + column];
                } else {
                    details[detail_index++] = coefficients[row * image.columns + column];
                }
            }
        }

        printf("\nChannel: %s (Maxval %zu)\n", channel_name, image.max_value);
        if (reconstruct) {
            const double step = 0.5 * pow(8.0, 50.0 / 99.0);
            for (size_t i = 0; i < count; i++)
                coefficients[i] = round(coefficients[i] / step) * step;
            if (!haar2d_inverse(coefficients, image.rows, image.columns,
                                (unsigned)parsed_levels)) {
                fprintf(stderr, "inverse Haar failed for %s channel\n", channel_name);
                free(details); free(ll); free(coefficients);
                img_free(&image);
                return 1;
            }
            for (size_t i = 0; i < count; i++) {
                double pixel = round(coefficients[i]);
                if (pixel < 0.0) pixel = 0.0;
                if (pixel > (double)image.max_value) pixel = (double)image.max_value;
                image.pixels[channel][i] = (uint16_t)pixel;
            }
        } else if (q50_measurement) {
            printf("q=50 rate-distortion measurement, channel %s (%zu coefficients):\n",
                   channel_name, count);
            if (!measure_q50(coefficients, image.pixels[channel], image.max_value,
                             image.rows, image.columns, (unsigned)parsed_levels)) {
                fprintf(stderr, "q=50 measurement failed for %s channel\n", channel_name);
                free(details); free(ll); free(coefficients);
                img_free(&image);
                return 1;
            }
        } else if (coding_comparison) {
            printf("Rice coding comparison, channel %s (%zu coefficients):\n",
                   channel_name, count);
            if (!compare_rice_coding(coefficients, count)) {
                fprintf(stderr, "Rice comparison failed for %s channel\n", channel_name);
                free(details); free(ll); free(coefficients);
                img_free(&image);
                return 1;
            }
        } else {
            print_stats("Final LL band", ll, ll_count);
            print_stats("All detail bands", details, detail_count);
            compare_quantization(coefficients, image.pixels[channel], image.max_value,
                                 image.rows, image.columns, ll_rows, ll_columns,
                                 (unsigned)parsed_levels);
        }
        free(details);
        free(ll);
        free(coefficients);
    }
    if (reconstruct && !write_reconstructed_image(argv[4], &image)) {
        img_free(&image);
        return 1;
    }
    if (reconstruct)
        printf("Reconstructed image written to: %s (q=50, Haar levels=%lu)\n",
               argv[4], parsed_levels);
    img_free(&image);
    return 0;
}
