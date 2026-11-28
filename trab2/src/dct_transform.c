#include "dct_transform.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define DCT_MAX_LENGTH 4096u
#define DCT_BLOCK_SIZE 8u

// Base ortonormal da DCT-II 8x8, calculada uma vez e dps reutilizada nos blocos
static const double dct8_basis[DCT_BLOCK_SIZE][DCT_BLOCK_SIZE] = {
    {0.35355339059327373, 0.35355339059327373, 0.35355339059327373,
     0.35355339059327373, 0.35355339059327373, 0.35355339059327373,
     0.35355339059327373, 0.35355339059327373},
    {0.49039264020161522, 0.41573480615127262, 0.27778511650980114,
     0.097545161008064166, -0.097545161008064096, -0.27778511650980098,
     -0.41573480615127267, -0.49039264020161522},
    {0.46193976625564337, 0.19134171618254492, -0.19134171618254486,
     -0.46193976625564337, -0.46193976625564342, -0.19134171618254517,
     0.191341716182545, 0.46193976625564326},
    {0.41573480615127262, -0.097545161008064096, -0.49039264020161522,
     -0.27778511650980109, 0.27778511650980092, 0.49039264020161533,
     0.097545161008063958, -0.41573480615127212},
    {0.35355339059327379, -0.35355339059327373, -0.35355339059327384,
     0.35355339059327368, 0.35355339059327384, -0.35355339059327334,
     -0.35355339059327356, 0.35355339059327329},
    {0.27778511650980114, -0.49039264020161522, 0.097545161008064152,
     0.41573480615127273, -0.41573480615127256, -0.097545161008064887,
     0.49039264020161516, -0.27778511650980076},
    {0.19134171618254492, -0.46193976625564342, 0.46193976625564326,
     -0.19134171618254495, -0.19134171618254528, 0.4619397662556437,
     -0.46193976625564354, 0.19134171618254314},
    {0.097545161008064166, -0.27778511650980109, 0.41573480615127273,
     -0.49039264020161533, 0.49039264020161522, -0.41573480615127201,
     0.2777851165098022, -0.097545161008062542}
};

static void fft_positive(double *real, double *imag, size_t n)
{
    size_t j = 0;
    const double pi = acos(-1.0);

    for (size_t i = 1; i < n; i++) {
        size_t bit = n >> 1;
        while ((j & bit) != 0) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            double temp = real[i]; real[i] = real[j]; real[j] = temp;
            temp = imag[i]; imag[i] = imag[j]; imag[j] = temp;
        }
    }

    for (size_t length = 2; length <= n; length <<= 1) {
        double angle = 2.0 * pi / (double)length;
        double step_real = cos(angle), step_imag = sin(angle);
        size_t half = length >> 1;
        for (size_t start = 0; start < n; start += length) {
            double twiddle_real = 1.0, twiddle_imag = 0.0;
            for (size_t k = 0; k < half; k++) {
                size_t even = start + k, odd = even + half;
                double odd_real = real[odd] * twiddle_real -
                                  imag[odd] * twiddle_imag;
                double odd_imag = real[odd] * twiddle_imag +
                                  imag[odd] * twiddle_real;
                double even_real = real[even], even_imag = imag[even];
                real[even] = even_real + odd_real;
                imag[even] = even_imag + odd_imag;
                real[odd] = even_real - odd_real;
                imag[odd] = even_imag - odd_imag;
                double next_real = twiddle_real * step_real -
                                   twiddle_imag * step_imag;
                twiddle_imag = twiddle_real * step_imag +
                               twiddle_imag * step_real;
                twiddle_real = next_real;
            }
        }
        if (length == n) break;
    }
}

static int valid_length(size_t n)
{
    return n != 0 && n <= DCT_MAX_LENGTH && (n & (n - 1)) == 0;
}

static void dct_forward(const double *input, double *output, size_t n)
{
    // Calcula a DCT-II com FFT
    const double pi = acos(-1.0);
    double real[2 * DCT_MAX_LENGTH], imag[2 * DCT_MAX_LENGTH];
    size_t fft_size = 2 * n;

    for (size_t i = 0; i < n; i++) {
        real[i] = input[i];
        imag[i] = 0.0;
        real[fft_size - 1 - i] = input[i];
        imag[fft_size - 1 - i] = 0.0;
    }
    fft_positive(real, imag, fft_size);
    for (size_t k = 0; k < n; k++) {
        double phase = pi * (double)k / (double)fft_size;
        double sum = 0.5 * (real[k] * cos(phase) - imag[k] * sin(phase));
        double scale = k == 0 ? sqrt(1.0 / (double)n)
                              : sqrt(2.0 / (double)n);
        output[k] = sum * scale;
    }
}

static void dct_inverse(const double *input, double *output, size_t n)
{
    const double pi = acos(-1.0);
    double real[2 * DCT_MAX_LENGTH] = {0.0};
    double imag[2 * DCT_MAX_LENGTH] = {0.0};
    size_t fft_size = 2 * n;

    real[0] = input[0] * sqrt(1.0 / (double)n);
    for (size_t k = 1; k < n; k++) {
        double scale = sqrt(2.0 / (double)n);
        double phase = pi * (double)k / (double)fft_size;
        double magnitude = input[k] * scale * 0.5;
        real[k] = magnitude * cos(phase);
        imag[k] = magnitude * sin(phase);
        real[fft_size - k] = real[k];
        imag[fft_size - k] = -imag[k];
    }
    fft_positive(real, imag, fft_size);
    for (size_t i = 0; i < n; i++) output[i] = real[i];
}

static int transform_2d(double *values, size_t rows, size_t columns,
                        int inverse)
{
    if (values == NULL || !valid_length(rows) || !valid_length(columns) ||
        rows > SIZE_MAX / columns ||
        (rows > columns ? rows : columns) > SIZE_MAX / sizeof(double))
        return 0;

    size_t length = rows > columns ? rows : columns;
    double *input = malloc(length * sizeof(*input));
    double *output = malloc(length * sizeof(*output));
    if (input == NULL || output == NULL) {
        free(input);
        free(output);
        return 0;
    }

    for (size_t row = 0; row < rows; row++) {
        double *line = values + row * columns;
        if (inverse) dct_inverse(line, output, columns);
        else dct_forward(line, output, columns);
        for (size_t col = 0; col < columns; col++) line[col] = output[col];
    }
    for (size_t col = 0; col < columns; col++) {
        for (size_t row = 0; row < rows; row++)
            input[row] = values[row * columns + col];
        if (inverse) dct_inverse(input, output, rows);
        else dct_forward(input, output, rows);
        for (size_t row = 0; row < rows; row++)
            values[row * columns + col] = output[row];
    }

    free(input);
    free(output);
    return 1;
}

int dct2d_forward(double *values, size_t rows, size_t columns)
{
    // Transforma primeiro as linhas e depois as colunas
    return transform_2d(values, rows, columns, 0);
}

int dct2d_inverse(double *values, size_t rows, size_t columns)
{
    return transform_2d(values, rows, columns, 1);
}

static int padded_length(size_t length, size_t *padded)
{
    if (length == 0 || length > SIZE_MAX - (DCT_BLOCK_SIZE - 1)) return 0;
    *padded = ((length + DCT_BLOCK_SIZE - 1) / DCT_BLOCK_SIZE) * DCT_BLOCK_SIZE;
    return 1;
}

int dct_padded_dimensions(size_t rows, size_t columns,
                          size_t *padded_rows, size_t *padded_columns)
{
    return padded_rows != NULL && padded_columns != NULL &&
           padded_length(rows, padded_rows) &&
           padded_length(columns, padded_columns) &&
           *padded_rows <= SIZE_MAX / *padded_columns;
}

static int transform_blocks(double *values, size_t rows, size_t columns,
                            int inverse)
{
    double block[DCT_BLOCK_SIZE * DCT_BLOCK_SIZE];
    double temporary[DCT_BLOCK_SIZE * DCT_BLOCK_SIZE];
    for (size_t row = 0; row < rows; row += DCT_BLOCK_SIZE) {
        for (size_t col = 0; col < columns; col += DCT_BLOCK_SIZE) {
            for (size_t y = 0; y < DCT_BLOCK_SIZE; y++)
                for (size_t x = 0; x < DCT_BLOCK_SIZE; x++)
                    block[y * DCT_BLOCK_SIZE + x] =
                        values[(row + y) * columns + col + x];
            if (!inverse) {
                // Aplica a DCT primeiro às linhas e depois às colunas
                for (size_t y = 0; y < DCT_BLOCK_SIZE; y++)
                    for (size_t k = 0; k < DCT_BLOCK_SIZE; k++) {
                        double sum = 0.0;
                        for (size_t x = 0; x < DCT_BLOCK_SIZE; x++)
                            sum += dct8_basis[k][x] *
                                   block[y * DCT_BLOCK_SIZE + x];
                        temporary[y * DCT_BLOCK_SIZE + k] = sum;
                    }
                for (size_t x = 0; x < DCT_BLOCK_SIZE; x++)
                    for (size_t k = 0; k < DCT_BLOCK_SIZE; k++) {
                        double sum = 0.0;
                        for (size_t y = 0; y < DCT_BLOCK_SIZE; y++)
                            sum += dct8_basis[k][y] *
                                   temporary[y * DCT_BLOCK_SIZE + x];
                        block[k * DCT_BLOCK_SIZE + x] = sum;
                    }
            } else {
                // A inversa usa a mesma base, na ordem inversa das dimensões
                for (size_t y = 0; y < DCT_BLOCK_SIZE; y++)
                    for (size_t x = 0; x < DCT_BLOCK_SIZE; x++) {
                        double sum = 0.0;
                        for (size_t k = 0; k < DCT_BLOCK_SIZE; k++)
                            sum += dct8_basis[k][y] *
                                   block[k * DCT_BLOCK_SIZE + x];
                        temporary[y * DCT_BLOCK_SIZE + x] = sum;
                    }
                for (size_t y = 0; y < DCT_BLOCK_SIZE; y++)
                    for (size_t x = 0; x < DCT_BLOCK_SIZE; x++) {
                        double sum = 0.0;
                        for (size_t k = 0; k < DCT_BLOCK_SIZE; k++)
                            sum += dct8_basis[k][x] *
                                   temporary[y * DCT_BLOCK_SIZE + k];
                        block[y * DCT_BLOCK_SIZE + x] = sum;
                    }
            }
            for (size_t y = 0; y < DCT_BLOCK_SIZE; y++)
                for (size_t x = 0; x < DCT_BLOCK_SIZE; x++)
                    values[(row + y) * columns + col + x] =
                        block[y * DCT_BLOCK_SIZE + x];
        }
    }
    return 1;
}

int dct_blocks_forward(const double *pixels, size_t rows, size_t columns,
                       double **coefficients, size_t *padded_rows,
                       size_t *padded_columns)
{
    if (pixels == NULL || coefficients == NULL || padded_rows == NULL ||
        padded_columns == NULL || rows == 0 || columns == 0 ||
        rows > SIZE_MAX / columns ||
        !dct_padded_dimensions(rows, columns, padded_rows, padded_columns) ||
        *padded_rows * *padded_columns > SIZE_MAX / sizeof(double))
        return 0;

    size_t count = *padded_rows * *padded_columns;
    double *result = malloc(count * sizeof(*result));
    if (result == NULL) return 0;

    // Repete as últimas amostras para completar blocos junto às margens
    for (size_t row = 0; row < *padded_rows; row++) {
        size_t source_row = row < rows ? row : rows - 1;
        for (size_t col = 0; col < *padded_columns; col++) {
            size_t source_col = col < columns ? col : columns - 1;
            result[row * *padded_columns + col] =
                pixels[source_row * columns + source_col];
        }
    }
    if (!transform_blocks(result, *padded_rows, *padded_columns, 0)) {
        free(result);
        return 0;
    }
    *coefficients = result;
    return 1;
}

int dct_blocks_inverse(double *coefficients, size_t padded_rows,
                       size_t padded_columns)
{
    if (coefficients == NULL || padded_rows == 0 || padded_columns == 0 ||
        padded_rows % DCT_BLOCK_SIZE != 0 ||
        padded_columns % DCT_BLOCK_SIZE != 0)
        return 0;
    return transform_blocks(coefficients, padded_rows, padded_columns, 1);
}
