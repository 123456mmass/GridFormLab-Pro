#include "math/eig.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace gfl::math {

namespace {

inline double sign_of(double a, double b) {
    return (b >= 0.0) ? std::fabs(a) : -std::fabs(a);
}

void hess_reduce(double* H, int n) {
    auto at = [&](int r, int c) -> double& { return H[(size_t)c * n + r]; };
    for (int m = 1; m < n - 1; ++m) {
        const int c = m - 1;
        int i = m;
        double x = at(m, c);
        for (int j = m + 1; j < n; ++j) {
            if (std::fabs(at(j, c)) > std::fabs(x)) {
                x = at(j, c);
                i = j;
            }
        }
        if (i != m) {
            for (int j = c; j < n; ++j) std::swap(at(i, j), at(m, j));
            for (int j = 0; j < n; ++j) std::swap(at(j, i), at(j, m));
        }
        if (x != 0.0) {
            for (int i2 = m + 1; i2 < n; ++i2) {
                const double y = at(i2, c) / x;
                if (y == 0.0) continue;
                at(i2, c) = y;
                for (int j = m; j < n; ++j) at(i2, j) -= y * at(m, j);
                for (int j = 0; j < n; ++j) at(j, m) += y * at(j, i2);
            }
        }
    }
}

} // namespace

int eigvals(const double* A, int n, double* wr, double* wi) {
    if (A == nullptr || wr == nullptr || wi == nullptr || n <= 0)
        return ERR_INPUT;
    for (int i = 0; i < n * n; ++i) {
        if (!std::isfinite(A[i])) return ERR_INPUT;
    }

    std::vector<double> H(A, A + (size_t)n * (size_t)n);
    auto at = [&](int r, int c) -> double& { return H[(size_t)c * n + r]; };

    hess_reduce(H.data(), n);

    double anorm = 0.0;
    for (int i = 0; i < n; ++i) {
        for (int j = std::max(i - 1, 0); j < n; ++j)
            anorm += std::fabs(at(i, j));
    }
    if (anorm == 0.0) {
        for (int i = 0; i < n; ++i) {
            wr[i] = at(i, i);
            wi[i] = 0.0;
        }
        return OK;
    }

    int nn = n - 1;
    double t = 0.0;
    const int MAXITS = 30;

    while (nn >= 0) {
        int its = 0;
        int l;
        do {
            for (l = nn; l >= 1; --l) {
                double s = std::fabs(at(l - 1, l - 1)) + std::fabs(at(l, l));
                if (s == 0.0) s = anorm;
                if (std::fabs(at(l, l - 1)) + s == s) break;
            }
            double x = at(nn, nn);
            if (l == nn) {
                wr[nn] = x + t;
                wi[nn] = 0.0;
                --nn;
            } else {
                double y = at(nn - 1, nn - 1);
                double w = at(nn, nn - 1) * at(nn - 1, nn);
                if (l == nn - 1) {
                    double p = 0.5 * (y - x);
                    double q = p * p + w;
                    double z = std::sqrt(std::fabs(q));
                    x += t;
                    if (q >= 0.0) {
                        z = p + sign_of(z, p);
                        wr[nn - 1] = wr[nn] = x + z;
                        if (z != 0.0) wr[nn] = x - w / z;
                        wi[nn - 1] = wi[nn] = 0.0;
                    } else {
                        wr[nn - 1] = wr[nn] = x + p;
                        wi[nn - 1] = -(wi[nn] = z);
                    }
                    nn -= 2;
                } else {
                    if (its == MAXITS) return ERR_INTERNAL;
                    if (its == 10 || its == 20) {
                        t += x;
                        for (int i = 0; i <= nn; ++i) at(i, i) -= x;
                        const double s = std::fabs(at(nn, nn - 1)) +
                                         std::fabs(at(nn - 1, nn - 2));
                        x = y = 0.75 * s;
                        w = -0.4375 * s * s;
                    }
                    ++its;
                    double p = 0.0, q = 0.0, r = 0.0, s = 0.0;
                    int m;
                    for (m = nn - 2; m >= l; --m) {
                        const double z = at(m, m);
                        const double rr = x - z;
                        const double ss = y - z;
                        p = (rr * ss - w) / at(m + 1, m) + at(m, m + 1);
                        q = at(m + 1, m + 1) - z - rr - ss;
                        r = at(m + 2, m + 1);
                        const double sn = std::fabs(p) + std::fabs(q) + std::fabs(r);
                        p /= sn;
                        q /= sn;
                        r /= sn;
                        if (m == l) break;
                        const double u = std::fabs(at(m, m - 1)) *
                                         (std::fabs(q) + std::fabs(r));
                        const double v = std::fabs(p) *
                                         (std::fabs(at(m - 1, m - 1)) + std::fabs(z) +
                                          std::fabs(at(m + 1, m + 1)));
                        if (u + v == v) break;
                    }
                    for (int i = m + 2; i <= nn; ++i) {
                        at(i, i - 2) = 0.0;
                        if (i != m + 2) at(i, i - 3) = 0.0;
                    }
                    for (int k = m; k <= nn - 1; ++k) {
                        if (k != m) {
                            p = at(k, k - 1);
                            q = at(k + 1, k - 1);
                            r = 0.0;
                            if (k != nn - 1) r = at(k + 2, k - 1);
                            if ((x = std::fabs(p) + std::fabs(q) + std::fabs(r)) != 0.0) {
                                p /= x;
                                q /= x;
                                r /= x;
                            }
                        }
                        if ((s = sign_of(std::sqrt(p * p + q * q + r * r), p)) == 0.0)
                            continue;
                        if (k == m) {
                            if (l != m) at(k, k - 1) = -at(k, k - 1);
                        } else {
                            at(k, k - 1) = -s * x;
                        }
                        p += s;
                        x = p / s;
                        y = q / s;
                        const double z = r / s;
                        q /= p;
                        r /= p;
                        for (int j = k; j <= nn; ++j) {
                            p = at(k, j) + q * at(k + 1, j);
                            if (k != nn - 1) {
                                p += r * at(k + 2, j);
                                at(k + 2, j) -= p * z;
                            }
                            at(k + 1, j) -= p * y;
                            at(k, j) -= p * x;
                        }
                        const int mmin = (nn < k + 3) ? nn : k + 3;
                        for (int i = l; i <= mmin; ++i) {
                            p = x * at(i, k) + y * at(i, k + 1);
                            if (k != nn - 1) {
                                p += z * at(i, k + 2);
                                at(i, k + 2) -= p * r;
                            }
                            at(i, k + 1) -= p * q;
                            at(i, k) -= p;
                        }
                    }
                }
            }
        } while (l < nn - 1);
    }
    return OK;
}

} // namespace gfl::math

extern "C" int gfl_eigvals(const double* A, int n, double* ev_re, double* ev_im) {
    return gfl::math::eigvals(A, n, ev_re, ev_im);
}
