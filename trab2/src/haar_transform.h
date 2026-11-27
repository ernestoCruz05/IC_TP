#ifndef HAAR_TRANSFORM_H
#define HAAR_TRANSFORM_H

#include <stddef.h>

/* Matriz row-major modificada no local; levels tem de estar entre 1 e 3. */
int haar2d_forward(double *values, size_t rows, size_t columns,
                   unsigned levels);
int haar2d_inverse(double *values, size_t rows, size_t columns,
                   unsigned levels);

#endif
