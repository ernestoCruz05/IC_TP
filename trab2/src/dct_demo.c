#include "dct_transform.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define ROWS 10
#define COLUMNS 13

int main(void)
{
    // Usa dimensões ímpares para testar o preenchimento das margens
    double original[ROWS * COLUMNS];
    for (size_t row = 0; row < ROWS; row++) {
        for (size_t col = 0; col < COLUMNS; col++) {
            original[row * COLUMNS + col] =
                (double)(row * 17 + col * 5 + (row * col) % 7);
        }
    }

    double *coefficients = NULL;
    size_t padded_rows, padded_columns;
    // A inversa deve recuperar os pixels dentro da precisão numérica
    if (!dct_blocks_forward(original, ROWS, COLUMNS, &coefficients,
                            &padded_rows, &padded_columns) ||
        !dct_blocks_inverse(coefficients, padded_rows, padded_columns)) {
        fputs("DCT transform failed\n", stderr);
        free(coefficients);
        return 1;
    }

    double max_error = 0.0;
    for (size_t row = 0; row < ROWS; row++) {
        for (size_t col = 0; col < COLUMNS; col++) {
            double error = fabs(coefficients[row * padded_columns + col] -
                                original[row * COLUMNS + col]);
            if (error > max_error) max_error = error;
        }
    }
    printf("Image %zux%zu padded to %zux%zu; max error after crop: %.12g\n",
           (size_t)COLUMNS, (size_t)ROWS, padded_columns, padded_rows,
           max_error);
    free(coefficients);
    return max_error < 1e-9 ? 0 : 1;
}
