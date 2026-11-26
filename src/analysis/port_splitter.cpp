#include "analysis/port_splitter.h"

#include <algorithm>
#include <cmath>

namespace gfl::analysis {

bool split_ibr_ports_uniform(const net::NetworkModel& net,
                             const net::PfResult& pf,
                             const dev::CaseDevices& in,
                             double rho,
                             dev::CaseDevices& out,
                             PortSplitSummary& summary_out,
                             std::string& err_out) {
    if (!std::isfinite(rho) || rho < -1e-12 || rho > 1.0 + 1e-12) {
        err_out = "rho must lie in [0, 1].";
        return false;
    }
    rho = std::clamp(rho, 0.0, 1.0);

    // Resolve each original port's PF dispatch and rating using exact DeviceRuntimeAllocation rules
    dev::DeviceRuntimeAllocation ref_alloc;
    if (!dev::materialize_device_allocation(net, pf, in, ref_alloc, err_out)) {
        return false;
    }

    out = in;
    out.ibrs.clear();
    summary_out = PortSplitSummary{};
    summary_out.rho_gfm = rho;
    summary_out.n_ports = ref_alloc.n_ibr;

    double rating_sum = 0.0;
    for (const auto& mi : ref_alloc.ibrs) rating_sum += mi.resolved_rating_mva;

    for (int q = 0; q < ref_alloc.n_ibr; ++q) {
        const auto& parent = ref_alloc.ibrs[static_cast<size_t>(q)];
        const auto& pspec = parent.spec;

        auto make_child = [&](const std::string& suffix, IbrMode mode, double share) {
            dev::IbrDeviceSpec ch = pspec;
            ch.id = pspec.id + suffix;
            ch.initial_mode = mode;
            ch.rating_rule = dev::IbrRatingRule::Explicit;
            ch.rating_mva = parent.resolved_rating_mva * share;
            ch.has_explicit_pq = true;
            ch.p_sched_sys_pu = parent.p0_sys_pu * share;
            ch.q_sched_sys_pu = parent.q0_sys_pu * share;
            // Keep parent machine-base inertia constant so system-base inertia scales linearly with share
            ch.param_overrides.has_M = true;
            ch.param_overrides.values.M = parent.resolved_params.M;

            if (pspec.post_trip_rule == dev::PostTripRule::Explicit) {
                ch.u_post_trip[0] = pspec.u_post_trip[0] * share;
                ch.u_post_trip[1] = pspec.u_post_trip[1] * share;
            } else if (pspec.post_trip_rule == dev::PostTripRule::ExplicitWeight) {
                ch.post_trip_weight = pspec.post_trip_weight * share;
            } else if (pspec.post_trip_rule == dev::PostTripRule::PmaxProportional) {
                ch.post_trip_pmax_mw = pspec.post_trip_pmax_mw * share;
            } else if (pspec.post_trip_rule == dev::PostTripRule::RatingProportional && rating_sum > 0.0) {
                ch.post_trip_rule = dev::PostTripRule::ExplicitWeight;
                ch.post_trip_weight = (parent.resolved_rating_mva / rating_sum) * share;
            }

            const int dev_idx = static_cast<int>(out.ibrs.size());
            out.ibrs.push_back(std::move(ch));
            summary_out.port_of_device.push_back(q);
            if (mode == IbrMode::GFM) summary_out.gfm_indices.push_back(dev_idx);
            else summary_out.gfl_indices.push_back(dev_idx);
        };

        if (rho <= 1e-12) {
            make_child("_GFL", IbrMode::GFL, 1.0);
        } else if (rho >= 1.0 - 1e-12) {
            make_child("_GFM", IbrMode::GFM, 1.0);
        } else {
            make_child("_GFM", IbrMode::GFM, rho);
            make_child("_GFL", IbrMode::GFL, 1.0 - rho);
        }
    }
    summary_out.n_devices_out = static_cast<int>(out.ibrs.size());
    return true;
}

bool apply_discrete_gfm_mask(const dev::CaseDevices& in,
                             const std::vector<int>& gfm_mask,
                             dev::CaseDevices& out) {
    if (gfm_mask.size() != in.ibrs.size()) return false;
    out = in;
    for (size_t q = 0; q < out.ibrs.size(); ++q) {
        out.ibrs[q].initial_mode = (gfm_mask[q] != 0) ? IbrMode::GFM : IbrMode::GFL;
    }
    return true;
}

} // namespace gfl::analysis
