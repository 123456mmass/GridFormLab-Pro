#include "math/linalg.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace gfl::math {

namespace {

int lu_factor_impl(double* A, int n, int* piv) {
    if (n <= 0) return ERR_INPUT;
    for (int k = 0; k < n; ++k) {
        int p = k;
        double best = std::fabs(A[(size_t)k * n + k]);
        for (int i = k + 1; i < n; ++i) {
            const double v = std::fabs(A[(size_t)k * n + i]);
            if (v > best) {
                best = v;
                p = i;
            }
        }
        piv[k] = p;
        if (best == 0.0) return ERR_SINGULAR;
        if (p != k) {
            for (int j = 0; j < n; ++j)
                std::swap(A[(size_t)j * n + k], A[(size_t)j * n + p]);
        }
        const double dkk = A[(size_t)k * n + k];
        double* col_k = A + (size_t)k * n;
        for (int i = k + 1; i < n; ++i) {
            col_k[i] /= dkk;
        }
        const int rem = n - k - 1;
#ifdef _OPENMP
#pragma omp parallel for schedule(static) if (n >= 256 && rem >= 32)
#endif
        for (int j = k + 1; j < n; ++j) {
            double* col_j = A + (size_t)j * n;
            const double akj = col_j[k];
            if (akj != 0.0) {
                for (int i = k + 1; i < n; ++i) {
                    col_j[i] -= col_k[i] * akj;
                }
            }
        }
    }
    return OK;
}

void lu_solve_impl(const double* A, int n, const int* piv, double* b) {
    for (int k = 0; k < n; ++k) {
        if (piv[k] != k) std::swap(b[k], b[piv[k]]);
    }
    for (int j = 0; j < n; ++j) {
        const double bj = b[j];
        if (bj != 0.0) {
            for (int i = j + 1; i < n; ++i)
                b[i] -= A[(size_t)j * n + i] * bj;
        }
    }
    for (int j = n - 1; j >= 0; --j) {
        double v = b[j];
        for (int i = j + 1; i < n; ++i)
            v -= A[(size_t)i * n + j] * b[i];
        b[j] = v / A[(size_t)j * n + j];
    }
}

double norm1_impl(const double* A, int n) {
    double worst = 0.0;
    for (int j = 0; j < n; ++j) {
        double cj = 0.0;
        for (int i = 0; i < n; ++i) cj += std::fabs(A[(size_t)j * n + i]);
        if (cj > worst) worst = cj;
    }
    return worst;
}

double rcond_via_solves_impl(std::vector<double>& A, int n) {
    if (n <= 0) return 0.0;
    std::vector<int> piv((size_t)n);
    if (lu_factor_impl(A.data(), n, piv.data()) != OK) return 0.0;
    const double anorm = norm1_impl(A.data(), n);
    double invn = 0.0;
    std::vector<double> b((size_t)n);
    for (int j = 0; j < n; ++j) {
        std::fill(b.begin(), b.end(), 0.0);
        b[j] = 1.0;
        lu_solve_impl(A.data(), n, piv.data(), b.data());
        double cj = 0.0;
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(b[i])) return 0.0;
            cj += std::fabs(b[i]);
        }
        if (cj > invn) invn = cj;
    }
    if (anorm == 0.0 || invn == 0.0) return 0.0;
    return 1.0 / (anorm * invn);
}

} // namespace

int lu_factor(double* A, int n, int* piv) {
    if (A == nullptr || piv == nullptr || n <= 0) return ERR_INPUT;
    return lu_factor_impl(A, n, piv);
}

int lu_solve(const double* LU, int n, const int* piv, double* b) {
    if (LU == nullptr || piv == nullptr || b == nullptr || n <= 0)
        return ERR_INPUT;
    lu_solve_impl(LU, n, piv, b);
    return OK;
}

int rcond(const double* A, int n, double* rcond_out) {
    if (rcond_out == nullptr) return ERR_INPUT;
    *rcond_out = 0.0;
    if (A == nullptr || n <= 0) return ERR_INPUT;
    std::vector<double> Acopy(A, A + (size_t)n * (size_t)n);
    *rcond_out = rcond_via_solves_impl(Acopy, n);
    return OK;
}

int solve(const double* A, const double* b, int n, double* x) {
    if (A == nullptr || b == nullptr || x == nullptr || n <= 0)
        return ERR_INPUT;
    std::vector<double> LU(A, A + (size_t)n * (size_t)n);
    std::vector<double> xr(b, b + (size_t)n);
    std::vector<int> piv((size_t)n);
    if (lu_factor_impl(LU.data(), n, piv.data()) != OK)
        return ERR_SINGULAR;
    lu_solve_impl(LU.data(), n, piv.data(), xr.data());
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(xr[i])) return ERR_SINGULAR;
    }
    std::copy(xr.begin(), xr.end(), x);
    return OK;
}

} // namespace gfl::math

extern "C" {
int gfl_lu_factor(double* A, int n, int* piv) {
    return gfl::math::lu_factor(A, n, piv);
}
int gfl_lu_solve(const double* LU, int n, const int* piv, double* b) {
    return gfl::math::lu_solve(LU, n, piv, b);
}
int gfl_rcond(const double* A, int n, double* rcond_out) {
    return gfl::math::rcond(A, n, rcond_out);
}
int gfl_solve(const double* A, const double* b, int n, double* x) {
    return gfl::math::solve(A, b, n, x);
}
}
