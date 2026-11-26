#include "observers/scr_screener.h"

#include "math/linalg.h"

#include <cmath>
#include <numeric>

namespace gfl::obs {

namespace {

double sg_transient_reactance(const dev::MaterializedSg& sg) {
    if (sg.spec.model == SgModelType::Kundur6) {
        const auto& p = sg.spec.kundur6;
        const double scale = p.machine.Mbase_MVA / p.system_base_MVA;
        const double kv = p.system_voltage_base_kV / p.machine.Vbase_kV;
        return (p.machine.Xl + p.machine.Lad_p) / (scale * kv * kv);
    }
    return sg.spec.classical.Xdp;
}

} // namespace

bool evaluate_pcc_scr(int target_ibr,
                      const std::vector<int>& gfm_set,
                      const std::vector<std::complex<double>>& ycur,
                      const dev::DeviceRuntimeAllocation& alloc,
                      const std::vector<double>& v0_mag,
                      const std::vector<int>& sg_online,
                      double z_gfm_pu,
                      ScrEval& out) {
    out = ScrEval{};
    if (target_ibr < 0 || target_ibr >= alloc.n_ibr) return false;
    const int nb = alloc.n_bus;
    if (nb <= 0 || static_cast<int>(ycur.size()) != nb * nb) return false;

    std::vector<std::complex<double>> ys = ycur;
    // Note: Ycur is row*nb+col or col*nb+row? In NetworkModel::build_dynamic_ybus, check layout:
    // Y_out[j * nb + i] (col-major)! Add diagonal source admittances at b * nb + b (symmetric idx).
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!sg_online[static_cast<size_t>(k)]) continue;
        const int bb = alloc.sgs[static_cast<size_t>(k)].bus_idx;
        const double xd = sg_transient_reactance(alloc.sgs[static_cast<size_t>(k)]);
        if (xd > 0.0) ys[static_cast<size_t>(bb) * nb + bb] += std::complex<double>(0.0, -1.0 / xd);
    }
    if (z_gfm_pu > 0.0) {
        for (int q : gfm_set) {
            if (q < 0 || q >= alloc.n_ibr) continue;
            const int bb = alloc.ibrs[static_cast<size_t>(q)].bus_idx;
            ys[static_cast<size_t>(bb) * nb + bb] += std::complex<double>(0.0, -1.0 / z_gfm_pu);
        }
    }

    const int n2 = 2 * nb;
    std::vector<double> M(static_cast<size_t>(n2) * n2, 0.0);
    std::vector<double> rhs(static_cast<size_t>(n2), 0.0);
    for (int c = 0; c < nb; ++c) {
        for (int r = 0; r < nb; ++r) {
            const auto y = ys[static_cast<size_t>(c) * nb + r];
            M[static_cast<size_t>(2 * c) * n2 + 2 * r] = y.real();
            M[static_cast<size_t>(2 * c) * n2 + 2 * r + 1] = y.imag();
            M[static_cast<size_t>(2 * c + 1) * n2 + 2 * r] = -y.imag();
            M[static_cast<size_t>(2 * c + 1) * n2 + 2 * r + 1] = y.real();
        }
    }
    const int tb = alloc.ibrs[static_cast<size_t>(target_ibr)].bus_idx;
    rhs[static_cast<size_t>(2 * tb)] = 1.0;

    std::vector<int> piv(static_cast<size_t>(n2), 0);
    if (math::lu_factor(M.data(), n2, piv.data()) != OK) return false;
    if (math::lu_solve(M.data(), n2, piv.data(), rhs.data()) != OK) return false;

    const double zth = std::hypot(rhs[static_cast<size_t>(2 * tb)],
                                  rhs[static_cast<size_t>(2 * tb + 1)]);
    const double vm = v0_mag[static_cast<size_t>(tb)];
    const double kappa = alloc.ibrs[static_cast<size_t>(target_ibr)].resolved_params.kappa;
    const double rated = (kappa > 0.0) ? (1.0 / kappa) : 0.0;
    if (!(zth > 0.0) || !(rated > 0.0) || !std::isfinite(vm)) return false;

    out.z_th_pu = zth;
    out.v0_mag_pu = vm;
    out.rated_pu = rated;
    out.scr = (vm * vm / zth) / rated;
    return std::isfinite(out.scr);
}

bool scr_subset_admissible(const std::vector<int>& gfm_set,
                           const std::vector<std::complex<double>>& ycur,
                           const dev::DeviceRuntimeAllocation& alloc,
                           const std::vector<double>& v0_mag,
                           const std::vector<int>& sg_online,
                           const std::vector<int>& ibr_online,
                           double scr_star,
                           double z_gfm_pu,
                           ScrFailureDetail* detail_out) {
    if (detail_out) {
        detail_out->weakest_ibr = -1;
        detail_out->weakest_scr = 1e300;
    }
    bool all_pass = true;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!ibr_online[static_cast<size_t>(q)]) continue;
        bool in_set = false;
        for (int g : gfm_set) {
            if (g == q) {
                in_set = true;
                break;
            }
        }
        if (in_set) continue;
        ScrEval ev;
        if (!evaluate_pcc_scr(q, gfm_set, ycur, alloc, v0_mag, sg_online, z_gfm_pu, ev)) {
            return false;
        }
        if (detail_out && ev.scr < detail_out->weakest_scr) {
            detail_out->weakest_scr = ev.scr;
            detail_out->weakest_ibr = q;
        }
        if (!(ev.scr > scr_star)) {
            all_pass = false;
            if (!detail_out) return false;
        }
    }
    return all_pass;
}

std::vector<int> find_min_scr_gfm_set(const std::vector<std::complex<double>>& ycur,
                                      const dev::DeviceRuntimeAllocation& alloc,
                                      const std::vector<double>& v0_mag,
                                      const std::vector<int>& sg_online,
                                      const std::vector<int>& ibr_online,
                                      double scr_star,
                                      int n_required,
                                      double z_gfm_pu) {
    std::vector<int> idx;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (ibr_online[static_cast<size_t>(q)]) idx.push_back(q);
    }
    const int m = static_cast<int>(idx.size());
    const int k1 = (n_required > 0) ? n_required : 1;
    const int kmax = (n_required > 0) ? n_required : m;
    for (int k = k1; k <= kmax && k <= m; ++k) {
        std::vector<int> comb(static_cast<size_t>(k));
        std::iota(comb.begin(), comb.end(), 0);
        while (true) {
            std::vector<int> S(static_cast<size_t>(k));
            for (int i = 0; i < k; ++i) S[static_cast<size_t>(i)] = idx[static_cast<size_t>(comb[static_cast<size_t>(i)])];
            if (scr_subset_admissible(S, ycur, alloc, v0_mag, sg_online, ibr_online, scr_star, z_gfm_pu, nullptr)) {
                return S;
            }
            int i = k - 1;
            while (i >= 0 && comb[static_cast<size_t>(i)] == m - k + i) --i;
            if (i < 0) break;
            ++comb[static_cast<size_t>(i)];
            for (int j = i + 1; j < k; ++j) comb[static_cast<size_t>(j)] = comb[static_cast<size_t>(j - 1)] + 1;
        }
    }
    return {};
}

void ScrScreener::reset(int n_ibr) {
    last_epoch_ = -1;
    last_sg_online_.clear();
    last_ibr_online_.clear();
    last_ibr_mode_.clear();
    scr_cache_.assign(static_cast<size_t>(n_ibr), -1.0);
    j_scr_cache_.assign(static_cast<size_t>(n_ibr), 0.0);
}

void ScrScreener::update_if_needed(long ycur_epoch,
                                   const std::vector<std::complex<double>>& ycur,
                                   const dev::DeviceRuntimeAllocation& alloc,
                                   const std::vector<double>& v0_mag,
                                   const std::vector<int>& sg_online,
                                   const std::vector<int>& ibr_online,
                                   const std::vector<IbrMode>& ibr_mode,
                                   double scr_star,
                                   double z_gfm_pu) {
    if (last_epoch_ == ycur_epoch &&
        last_sg_online_ == sg_online &&
        last_ibr_online_ == ibr_online &&
        last_ibr_mode_ == ibr_mode) {
        return;
    }
    last_epoch_ = ycur_epoch;
    last_sg_online_ = sg_online;
    last_ibr_online_ = ibr_online;
    last_ibr_mode_ = ibr_mode;

    std::vector<int> committed;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (ibr_online[static_cast<size_t>(q)] && ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) {
            committed.push_back(q);
        }
    }

    constexpr double kScrEps = 1e-9;
    scr_cache_.assign(static_cast<size_t>(alloc.n_ibr), -1.0);
    j_scr_cache_.assign(static_cast<size_t>(alloc.n_ibr), 0.0);
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!ibr_online[static_cast<size_t>(q)]) continue;
        ScrEval ev;
        if (evaluate_pcc_scr(q, committed, ycur, alloc, v0_mag, sg_online, z_gfm_pu, ev)) {
            scr_cache_[static_cast<size_t>(q)] = ev.scr;
            const double s = std::max(ev.scr, kScrEps);
            double js = scr_star / s - 1.0;
            if (js < 0.0) js = 0.0;
            if (js > 1.0) js = 1.0;
            j_scr_cache_[static_cast<size_t>(q)] = js;
        }
    }
}

bool ScrScreener::all_gfl_sufficient(double scr_star,
                                     const std::vector<int>& ibr_online,
                                     const std::vector<IbrMode>& ibr_mode) const {
    for (size_t q = 0; q < scr_cache_.size(); ++q) {
        if (!ibr_online[q]) continue;
        if (ibr_mode[q] == IbrMode::GFM) continue;
        if (!(scr_cache_[q] > scr_star)) return false;
    }
    return true;
}

} // namespace gfl::obs
