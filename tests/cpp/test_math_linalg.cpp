#include "math/eig.h"
#include "math/fd_coloring.h"
#include "math/linalg.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static int g_pass = 0, g_fail = 0;

#define CHECK_MSG(cond, ...)                                                \
    do {                                                                    \
        if (cond) { ++g_pass; }                                             \
        else { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
               std::printf(__VA_ARGS__); std::printf("\n"); }               \
    } while (0)

static uint64_t bits_of(double d) {
    uint64_t u = 0;
    std::memcpy(&u, &d, sizeof(u));
    return u;
}

static bool read_doubles(const std::string& path, std::vector<double>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    f.seekg(0, std::ios::beg);
    if (n < 0 || (n % 8) != 0) return false;
    out.resize(static_cast<size_t>(n / 8));
    f.read(reinterpret_cast<char*>(out.data()), n);
    return static_cast<bool>(f);
}

static bool read_hex_doubles(const std::string& path, std::vector<double>& out) {
    std::ifstream f(path);
    if (!f) return false;
    out.clear();
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        if (line.size() < 16) return false;
        uint64_t u = 0;
        for (int k = 0; k < 16; ++k) {
            const char c = line[static_cast<size_t>(k)];
            u <<= 4;
            if (c >= '0' && c <= '9') u |= static_cast<uint64_t>(c - '0');
            else if (c >= 'A' && c <= 'F') u |= static_cast<uint64_t>(c - 'A' + 10);
            else if (c >= 'a' && c <= 'f') u |= static_cast<uint64_t>(c - 'a' + 10);
            else return false;
        }
        double d = 0.0;
        std::memcpy(&d, &u, sizeof(d));
        out.push_back(d);
    }
    return true;
}

static void test_lu_and_rcond() {
    const double A[9] = {4.0, 1.0, 0.0,
                         1.0, 3.0, 1.0,
                         0.0, 1.0, 2.0};
    const double b[3] = {1.0, 2.0, 3.0};
    double x[3] = {0.0, 0.0, 0.0};
    CHECK_MSG(gfl::math::solve(A, b, 3, x) == gfl::OK, "solve 3x3");
    double rmax = 0.0;
    for (int i = 0; i < 3; ++i) {
        double s = 0.0;
        for (int j = 0; j < 3; ++j) s += A[j * 3 + i] * x[j];
        rmax = std::max(rmax, std::fabs(s - b[i]));
    }
    CHECK_MSG(rmax < 1e-13, "solve residual=%.3e", rmax);

    double rc = 0.0;
    CHECK_MSG(gfl::math::rcond(A, 3, &rc) == gfl::OK, "rcond");
    CHECK_MSG(rc > 0.05 && rc < 0.5, "rcond=%g", rc);

    const double S[4] = {1.0, 2.0, 2.0, 4.0};
    double xs[2] = {0.0, 0.0};
    CHECK_MSG(gfl::math::solve(S, b, 2, xs) == gfl::ERR_SINGULAR, "singular detect");
    double rcs = 1.0;
    CHECK_MSG(gfl::math::rcond(S, 2, &rcs) == gfl::OK && rcs == 0.0, "singular rcond=%g", rcs);
}

static void test_eigvals() {
    const double A[4] = {1.0, 2.0, -2.0, 1.0};
    double re[2] = {}, im[2] = {};
    CHECK_MSG(gfl::math::eigvals(A, 2, re, im) == gfl::OK, "eig 2x2");
    CHECK_MSG(std::fabs(re[0] - 1.0) < 1e-13 && std::fabs(re[1] - 1.0) < 1e-13, "eig real");
    CHECK_MSG(std::fabs(std::fabs(im[0]) - 2.0) < 1e-13 && im[0] * im[1] < 0.0, "eig imag");

    const double B[16] = {
         2.0,  1.0, -1.0,  0.5,
         1.0,  4.0,  0.5, -2.0,
        -1.0,  0.5,  3.0,  1.5,
         0.5, -2.0,  1.5,  5.0
    };
    const double want[4] = {0.15728164, 3.12130135, 3.90153940, 6.81987762};
    double rb[4] = {}, ib[4] = {};
    CHECK_MSG(gfl::math::eigvals(B, 4, rb, ib) == gfl::OK, "eig 4x4");
    for (int k = 0; k < 4; ++k) {
        double best = 1e30;
        for (int j = 0; j < 4; ++j) best = std::min(best, std::fabs(rb[j] - want[k]));
        CHECK_MSG(best < 1e-8 && std::fabs(ib[k]) < 1e-12, "eig 4x4 mismatch");
    }
}

static void test_coloring() {
    gfl::math::FdColoring col;
    col.reset(4);
    col.mark(0, 0);
    col.mark(1, 1);
    col.mark(2, 0);
    col.mark(3, 1);
    col.build_colors();
    CHECK_MSG(col.num_colors() == 2, "expected 2 colors got %d", col.num_colors());
    CHECK_MSG(col.col_color[0] != col.col_color[2], "cols 0 and 2 must not share color");
    CHECK_MSG(col.col_color[1] != col.col_color[3], "cols 1 and 3 must not share color");
}

static void test_legacy_golden_vectors() {
    const std::string gdir = "C:/Users/LAB407/Desktop/Project/GridFormLab-GFM/engine/src/core/tests/golden";
    std::vector<double> A, b, wantx, wantrc;
    if (!read_doubles(gdir + "/solve_A.bin", A) ||
        !read_doubles(gdir + "/solve_b.bin", b) ||
        !read_doubles(gdir + "/solve_x.bin", wantx) ||
        !read_hex_doubles(gdir + "/rcond_golden.txt", wantrc)) {
        std::printf("INFO: legacy golden dir not found, skipping golden bit-identity\n");
        return;
    }
    const int n = static_cast<int>(b.size());
    std::vector<double> x(static_cast<size_t>(n), 0.0);
    CHECK_MSG(gfl::math::solve(A.data(), b.data(), n, x.data()) == gfl::OK, "golden solve");
    int bad = 0;
    for (int i = 0; i < n; ++i) {
        if (bits_of(x[static_cast<size_t>(i)]) != bits_of(wantx[static_cast<size_t>(i)])) ++bad;
    }
    CHECK_MSG(bad == 0, "golden solve bit-exact mismatch (%d elems)", bad);

    double rc = 0.0;
    CHECK_MSG(gfl::math::rcond(A.data(), n, &rc) == gfl::OK, "golden rcond call");
    CHECK_MSG(bits_of(rc) == bits_of(wantrc[0]), "golden rcond bit-exact mismatch");
}

int main() {
    test_lu_and_rcond();
    test_eigvals();
    test_coloring();
    test_legacy_golden_vectors();
    std::printf("test_math_linalg: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
