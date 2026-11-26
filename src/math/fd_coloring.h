#ifndef GFL_HYBRID_MATH_FD_COLORING_H
#define GFL_HYBRID_MATH_FD_COLORING_H

#include <cstdint>
#include <vector>

namespace gfl::math {

// Bitset sparsity pattern + greedy graph coloring for finite-difference Jacobians.
struct FdColoring {
    int dim = 0;
    int words_per_col = 0;
    std::vector<uint64_t> pattern;            // col * words_per_col + (row >> 6)
    std::vector<std::vector<int>> col_rows;   // non-zero row indices per column
    std::vector<int> col_color;               // color index per column
    std::vector<std::vector<int>> color_cols; // columns grouped by color

    void reset(int n);
    void clear_pattern();
    void mark(int col, int row);
    bool is_marked(int col, int row) const;
    void build_colors();
    int num_colors() const { return static_cast<int>(color_cols.size()); }
};

} // namespace gfl::math

#endif // GFL_HYBRID_MATH_FD_COLORING_H
