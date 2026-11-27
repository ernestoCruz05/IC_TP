#include "haar_transform.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HAAR_MAX_LEVELS 3

static size_t low_length(size_t length)
{
    return length / 2 + length % 2;
}

static void forward_line(double *line, size_t length, double *temporary)
{
    size_t low = low_length(length);
    size_t high = length / 2;

    for (size_t i = 0; i < high; i++) {
        double first = line[2 * i];
        double second = line[2 * i + 1];
        // A média fica na banda baixa e a diferença guarda o detalhe
        temporary[i] = (first + second) / 2.0;
        temporary[low + i] = (first - second) / 2.0;
    }
    if (length % 2 != 0) {
        // Sem par, a última amostra passa intacta para a banda baixa
        temporary[low - 1] = line[length - 1];
    }
    memcpy(line, temporary, length * sizeof(*line));
}

static void inverse_line(double *line, size_t length, double *temporary)
{
    size_t low = low_length(length);
    size_t high = length / 2;

    for (size_t i = 0; i < high; i++) {
        double average = line[i];
        double difference = line[low + i];
        temporary[2 * i] = average + difference;
        temporary[2 * i + 1] = average - difference;
    }
    if (length % 2 != 0) {
        temporary[length - 1] = line[low - 1];
    }
    memcpy(line, temporary, length * sizeof(*line));
}

static int valid_arguments(const double *values, size_t rows,
                           size_t columns, unsigned levels)
{
    return values != NULL && rows != 0 && columns != 0 &&
           rows <= SIZE_MAX / columns && levels >= 1 &&
           levels <= HAAR_MAX_LEVELS;
}

static void transform_level(double *values, size_t rows, size_t columns,
                            size_t stride, double *temporary,
                            double *line_buffer, int inverse)
{
    void (*transform)(double *, size_t, double *) =
        inverse ? inverse_line : forward_line;

    if (inverse) {
        // A inversa desfaz primeiro a transformacao vertical e depois a horizontal
        for (size_t column = 0; column < columns; column++) {
            for (size_t row = 0; row < rows; row++) {
                temporary[row] = values[row * stride + column];
            }
            transform(temporary, rows, line_buffer);
            for (size_t row = 0; row < rows; row++) {
                values[row * stride + column] = temporary[row];
            }
        }
        for (size_t row = 0; row < rows; row++) {
            transform(values + row * stride, columns, line_buffer);
        }
    } else {
        // Primeiro transforma os pares horizontais de cada linha
        for (size_t row = 0; row < rows; row++) {
            transform(values + row * stride, columns, line_buffer);
        }

        // Depois transforma as colunas, formando as quatro sub-bandas
        for (size_t column = 0; column < columns; column++) {
            for (size_t row = 0; row < rows; row++) {
                temporary[row] = values[row * stride + column];
            }
            transform(temporary, rows, line_buffer);
            for (size_t row = 0; row < rows; row++) {
                values[row * stride + column] = temporary[row];
            }
        }
    }
}

int haar2d_forward(double *values, size_t rows, size_t columns,
                   unsigned levels)
{
    if (!valid_arguments(values, rows, columns, levels)) {
        return 0;
    }
    size_t max_dimension = rows > columns ? rows : columns;
    if (max_dimension > SIZE_MAX / sizeof(double)) {
        return 0;
    }
    double *temporary = malloc(max_dimension * sizeof(*temporary));
    double *line_buffer = malloc(max_dimension * sizeof(*line_buffer));
    if (temporary == NULL || line_buffer == NULL) {
        free(temporary);
        free(line_buffer);
        return 0;
    }

    size_t active_rows = rows;
    size_t active_columns = columns;
    for (unsigned level = 0; level < levels; level++) {
        // Cada nível seguinte transforma apenas a região LL anterior
        transform_level(values, active_rows, active_columns, columns,
                        temporary, line_buffer, 0);
        active_rows = low_length(active_rows);
        active_columns = low_length(active_columns);
    }

    free(temporary);
    free(line_buffer);
    return 1;
}

int haar2d_inverse(double *values, size_t rows, size_t columns,
                   unsigned levels)
{
    if (!valid_arguments(values, rows, columns, levels)) {
        return 0;
    }
    size_t max_dimension = rows > columns ? rows : columns;
    if (max_dimension > SIZE_MAX / sizeof(double)) {
        return 0;
    }
    double *temporary = malloc(max_dimension * sizeof(*temporary));
    double *line_buffer = malloc(max_dimension * sizeof(*line_buffer));
    if (temporary == NULL || line_buffer == NULL) {
        free(temporary);
        free(line_buffer);
        return 0;
    }

    size_t level_rows[HAAR_MAX_LEVELS];
    size_t level_columns[HAAR_MAX_LEVELS];
    size_t active_rows = rows;
    size_t active_columns = columns;
    for (unsigned level = 0; level < levels; level++) {
        level_rows[level] = active_rows;
        level_columns[level] = active_columns;
        active_rows = low_length(active_rows);
        active_columns = low_length(active_columns);
    }

    // A inversa percorre os níveis do mais profundo para o primeiro
    for (unsigned level = levels; level > 0; level--) {
        transform_level(values, level_rows[level - 1],
                        level_columns[level - 1], columns, temporary,
                        line_buffer, 1);
    }

    free(temporary);
    free(line_buffer);
    return 1;
}
