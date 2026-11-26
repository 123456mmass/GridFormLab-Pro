#include "methods/adaptive_restoration/freq_restore.h"

#include "devices/sg_kundur6_gov.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace gfl::methods::adaptive {

namespace {

void droop_allocate(double total,
                    const std::vector<double>& weights,
                    const std::vector<double>& lo,
                    const std::vector<double>& hi,
                    const std::vector<char>& active,
                    std::vector<double>& out) {
    const int n = static_cast<int>(weights.size());
    out.assign(static_cast<size_t>(n), 0.0);
    std::vector<char> free_mask = active;
    double rem = total;

    for (int iter = 0; iter < n; ++iter) {
        double w_sum = 0.0;
        int n_free = 0;
        for (int k = 0; k < n; ++k) {
            const size_t ki = static_cast<size_t>(k);
            if (!free_mask[ki]) continue;
            w_sum += std::max(0.0, weights[ki]);
            ++n_free;
        }
        if (n_free == 0) break;

        bool clipped = false;
        for (int k = 0; k < n; ++k) {
            const size_t ki = static_cast<size_t>(k);
            if (!free_mask[ki]) continue;
            const double share = (w_sum > 0.0)
                ? (std::max(0.0, weights[ki]) / w_sum)
                : (1.0 / static_cast<double>(n_free));
            const double cand = rem * share;
            if (cand < lo[ki] - 1e-12) {
                out[ki] = lo[ki];
                rem -= lo[ki];
                free_mask[ki] = 0;
                clipped = true;
            } else if (cand > hi[ki] + 1e-12) {
                out[ki] = hi[ki];
                rem -= hi[ki];
                free_mask[ki] = 0;
                clipped = true;
            }
        }
        if (!clipped) {
            for (int k = 0; k < n; ++k) {
                const size_t ki = static_cast<size_t>(k);
                if (!free_mask[ki]) continue;
                const double share = (w_sum > 0.0)
                    ? (std::max(0.0, weights[ki]) / w_sum)
                    : (1.0 / static_cast<double>(n_free));
                out[ki] = std::clamp(rem * share, lo[ki], hi[ki]);
            }
            break;
        }
    }
}

} // namespace

void FreqRestoreCoordinator::init(int n_sg, int /*n_ibr*/, double f0_hz) {
    f0_hz_ = f0_hz;
    sg_trim_total_ = 0.0;
    sg_trim_pu_.assign(static_cast<size_t>(n_sg), 0.0);
    gfm_trim_pu_ = 0.0;
}

void FreqRestoreCoordinator::on_discontinuity() {
    // Preserve smooth secondary integral state across events
}

double FreqRestoreCoordinator::sg_trim(int sg_idx) const {
    if (sg_idx < 0 || sg_idx >= static_cast<int>(sg_trim_pu_.size())) return 0.0;
    return sg_trim_pu_[static_cast<size_t>(sg_idx)];
}

void FreqRestoreCoordinator::step(engine::SimulationSession& session,
                                  const MethodConfig& mcfg,
                                  double h_s,
                                  bool load_restore_done,
                                  bool rd_moving) {
    const auto& fr = mcfg.freq_restore;
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    if (!(h_s > 0.0)) return;

    int sg_live = 0;
    for (int k = 0; k < alloc.n_sg; ++k) {
        const size_t ki = static_cast<size_t>(k);
        if (st.sg_online[ki] && alloc.sgs[ki].spec.model == SgModelType::Kundur6) {
            ++sg_live;
        }
    }

    if (fr.sg_enabled && st.freq_obs.q_meas_t >= 0.0 && load_restore_done && !rd_moving && sg_live > 0) {
        std::vector<double> trim_lo(static_cast<size_t>(alloc.n_sg), 0.0);
        std::vector<double> trim_hi(static_cast<size_t>(alloc.n_sg), 0.0);
        std::vector<double> weights(static_cast<size_t>(alloc.n_sg), 0.0);
        std::vector<char> active(static_cast<size_t>(alloc.n_sg), 0);

        double trim_lower = 0.0;
        double trim_upper = 0.0;

        for (int k = 0; k < alloc.n_sg; ++k) {
            const size_t ki = static_cast<size_t>(k);
            if (!st.sg_online[ki] || alloc.sgs[ki].spec.model != SgModelType::Kundur6) {
                sg_trim_pu_[ki] = 0.0;
                continue;
            }
            const auto* k6 = static_cast<const dev::SgKundur6Device*>(alloc.sgs[ki].device.get());
            double lo_k = 0.0;
            double hi_k = 0.0;
            if (!k6->trim_bounds(&st.xs[static_cast<size_t>(alloc.sgs[ki].state_offset)],
                                 st.u_sg[2 * ki], mcfg.redispatch.margin_pu, lo_k, hi_k)) {
                sg_trim_pu_[ki] = 0.0;
                continue;
            }
            active[ki] = 1;
            trim_lo[ki] = lo_k;
            trim_hi[ki] = hi_k;
            weights[ki] = k6->droop_sys();
            trim_lower += lo_k;
            trim_upper += hi_k;
        }

        const double lo = std::max(-fr.sg_max_trim_pu, trim_lower);
        const double hi = std::min(fr.sg_max_trim_pu, trim_upper);
        if (lo <= hi) {
            const double err = f0_hz_ - st.freq_obs.q_f_sys;
            const double eff = (std::fabs(err) <= fr.sg_deadband_hz) ? 0.0 : err;
            const double want = std::clamp(sg_trim_total_ + fr.sg_ki * eff * h_s, lo, hi);
            const double delta = fr.sg_rate_pu_s * h_s;
            sg_trim_total_ = std::clamp(sg_trim_total_ + std::clamp(want - sg_trim_total_, -delta, delta), lo, hi);

            if (mcfg.recovery.enabled) {
                droop_allocate(sg_trim_total_, weights, trim_lo, trim_hi, active, sg_trim_pu_);
            } else {
                std::vector<double> cap_w(static_cast<size_t>(alloc.n_sg), 0.0);
                for (int k = 0; k < alloc.n_sg; ++k) {
                    const size_t ki = static_cast<size_t>(k);
                    if (!active[ki]) continue;
                    cap_w[ki] = (sg_trim_total_ >= 0.0) ? std::max(0.0, trim_hi[ki]) : std::max(0.0, -trim_lo[ki]);
                }
                droop_allocate(sg_trim_total_, cap_w, trim_lo, trim_hi, active, sg_trim_pu_);
            }

            for (int k = 0; k < alloc.n_sg; ++k) {
                const size_t ki = static_cast<size_t>(k);
                if (!st.sg_online[ki]) continue;
                session.set_sg_ref_and_trim(k, st.u_sg[2 * ki], sg_trim_pu_[ki]);
            }
        }
    }

    if (fr.gfm_enabled && alloc.n_ibr > 0 && st.freq_obs.q_meas_t >= 0.0 && !rd_moving) {
        const double df = f0_hz_ - st.freq_obs.q_f_sys;
        const double ef = (std::fabs(df) > fr.gfm_deadband_hz)
            ? (df - std::copysign(fr.gfm_deadband_hz, df))
            : 0.0;
        const double raw = gfm_trim_pu_ + fr.gfm_ki * ef * h_s;
        const double max_step = fr.gfm_rate_pu_s * h_s;
        gfm_trim_pu_ = std::clamp(std::clamp(raw, gfm_trim_pu_ - max_step, gfm_trim_pu_ + max_step),
                                  -fr.gfm_max_trim_pu, fr.gfm_max_trim_pu);
        double cap_sum = 0.0;
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const size_t qi = static_cast<size_t>(q);
            if (st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFM) {
                cap_sum += alloc.ibrs[qi].resolved_rating_mva;
            }
        }
        if (cap_sum > 0.0) {
            for (int q = 0; q < alloc.n_ibr; ++q) {
                const size_t qi = static_cast<size_t>(q);
                if (st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFM) {
                    const double share = alloc.ibrs[qi].resolved_rating_mva / cap_sum;
                    const double base_p = alloc.ibrs[qi].has_u_post_trip ? alloc.ibrs[qi].u_post_trip[0]
                                                                        : alloc.ibrs[qi].u0[0];
                    const double p_cmd = fr.gfm_additive ? (base_p + gfm_trim_pu_ * share) : base_p;
                    session.set_ibr_ref(q, p_cmd, st.u_live[3 * qi + 1], 0.0);
                }
            }
        }
    }
}

} // namespace gfl::methods::adaptive
