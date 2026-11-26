#ifndef GFL_HYBRID_MATH_LINALG_H
#define GFL_HYBRID_MATH_LINALG_H

#include "gfl_hybrid/types.h"

namespace gfl::math {

// Column-major dense LU factorization with partial pivoting (A[col * n + row]).
// Produces bit-identical arithmetic and pivot decisions to the reference kernel.
int lu_factor(double* A, int n, int* piv);

// Triangular solve (L U) x = P b using factorization from lu_factor.
// Overwrites b (length n) with solution x.
int lu_solve(const double* LU, int n, const int* piv, double* b);

// Exact 1-norm condition reciprocal estimate via n unit-vector solves.
int rcond(const double* A, int n, double* rcond_out);

// Convenience linear solve A x = b (A untouched, column-major n x n).
int solve(const double* A, const double* b, int n, double* x);

} // namespace gfl::math

extern "C" {
GFL_HYBRID_API int gfl_lu_factor(double* A, int n, int* piv);
GFL_HYBRID_API int gfl_lu_solve(const double* LU, int n, const int* piv, double* b);
GFL_HYBRID_API int gfl_rcond(const double* A, int n, double* rcond_out);
GFL_HYBRID_API int gfl_solve(const double* A, const double* b, int n, double* x);
}

#endif // GFL_HYBRID_MATH_LINALG_H
