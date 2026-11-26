#include "math/fd_coloring.h"

#include <algorithm>
#include <cstddef>

namespace gfl::math {

void FdColoring::reset(int n) {
    dim = n;
    words_per_col = (n + 63) / 64;
    pattern.assign(static_cast<size_t>(n) * static_cast<size_t>(words_per_col), 0ULL);
    col_rows.assign(static_cast<size_t>(n), {});
    col_color.assign(static_cast<size_t>(n), -1);
    color_cols.clear();
}

void FdColoring::clear_pattern() {
    std::fill(pattern.begin(), pattern.end(), 0ULL);
}

void FdColoring::mark(int col, int row) {
    if (col < 0 || col >= dim || row < 0 || row >= dim) return;
    pattern[static_cast<size_t>(col) * static_cast<size_t>(words_per_col) +
            static_cast<size_t>(row >> 6)] |= (1ULL << (row & 63));
}

bool FdColoring::is_marked(int col, int row) const {
    if (col < 0 || col >= dim || row < 0 || row >= dim) return false;
    const uint64_t w = pattern[static_cast<size_t>(col) * static_cast<size_t>(words_per_col) +
                               static_cast<size_t>(row >> 6)];
    return ((w >> (row & 63)) & 1ULL) != 0ULL;
}

void FdColoring::build_colors() {
    if (dim <= 0) {
        col_rows.clear();
        col_color.clear();
        color_cols.clear();
        return;
    }
    std::vector<std::vector<int>> row_cols(static_cast<size_t>(dim));
    for (int j = 0; j < dim; ++j) {
        col_rows[static_cast<size_t>(j)].clear();
        const uint64_t* pj = &pattern[static_cast<size_t>(j) * static_cast<size_t>(words_per_col)];
        for (int i = 0; i < dim; ++i) {
            if ((pj[i >> 6] >> (i & 63)) & 1ULL) {
                col_rows[static_cast<size_t>(j)].push_back(i);
                row_cols[static_cast<size_t>(i)].push_back(j);
            }
        }
    }

    std::vector<int> order(static_cast<size_t>(dim));
    for (int j = 0; j < dim; ++j) order[static_cast<size_t>(j)] = j;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return col_rows[static_cast<size_t>(a)].size() >
               col_rows[static_cast<size_t>(b)].size();
    });

    std::fill(col_color.begin(), col_color.end(), -1);
    std::vector<char> used(static_cast<size_t>(dim) + 1, 0);
    for (int jj = 0; jj < dim; ++jj) {
        const int j = order[static_cast<size_t>(jj)];
        std::fill(used.begin(), used.end(), 0);
        const auto& rows = col_rows[static_cast<size_t>(j)];
        for (size_t r = 0; r < rows.size(); ++r) {
            const int i = rows[r];
            const auto& cols = row_cols[static_cast<size_t>(i)];
            for (size_t q = 0; q < cols.size(); ++q) {
                const int k = cols[q];
                if (k != j && col_color[static_cast<size_t>(k)] >= 0)
                    used[static_cast<size_t>(col_color[static_cast<size_t>(k)])] = 1;
            }
        }
        int cc = 0;
        while (used[static_cast<size_t>(cc)]) ++cc;
        col_color[static_cast<size_t>(j)] = cc;
    }

    int ncol = 0;
    for (int j = 0; j < dim; ++j) {
        if (col_color[static_cast<size_t>(j)] >= ncol)
            ncol = col_color[static_cast<size_t>(j)] + 1;
    }
    color_cols.assign(static_cast<size_t>(ncol), {});
    for (int j = 0; j < dim; ++j)
        color_cols[static_cast<size_t>(col_color[static_cast<size_t>(j)])].push_back(j);
}

} // namespace gfl::math
