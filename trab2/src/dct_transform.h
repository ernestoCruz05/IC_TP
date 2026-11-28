#ifndef DCT_TRANSFORM_H
#define DCT_TRANSFORM_H

#include <stddef.h>

// DCT-II 2D genérica, para dimensões potência de dois 
int dct2d_forward(double *values, size_t rows, size_t columns);
int dct2d_inverse(double *values, size_t rows, size_t columns);

// Completa as margens e transforma blocos de 8x8
int dct_blocks_forward(const double *pixels, size_t rows, size_t columns,
                       double **coefficients, size_t *padded_rows,
                       size_t *padded_columns);
int dct_blocks_inverse(double *coefficients, size_t padded_rows,
                       size_t padded_columns);
int dct_padded_dimensions(size_t rows, size_t columns,
                          size_t *padded_rows, size_t *padded_columns);

#endif
