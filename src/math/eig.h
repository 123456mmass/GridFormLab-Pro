#ifndef GFL_HYBRID_MATH_EIG_H
#define GFL_HYBRID_MATH_EIG_H

#include "gfl_hybrid/types.h"

namespace gfl::math {

// Eigenvalues of a general real column-major n x n matrix via
// Hessenberg reduction + Francis double-shift QR iteration.
int eigvals(const double* A, int n, double* ev_re, double* ev_im);

} // namespace gfl::math

extern "C" {
GFL_HYBRID_API int gfl_eigvals(const double* A, int n, double* ev_re, double* ev_im);
}

#endif // GFL_HYBRID_MATH_EIG_H
