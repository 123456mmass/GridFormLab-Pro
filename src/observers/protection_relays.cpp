#include "observers/protection_relays.h"

#include <cmath>
#include <complex>

namespace gfl::obs {

namespace {
constexpr double kDeg2Rad = 0.017453292519943295;
} // namespace

void ProtectionState::init(int n_sg, int n_branches) {
    uv_since.assign(static_cast<size_t>(n_sg), -1.0);
    us_since.assign(static_cast<size_t>(n_sg), -1.0);
    os_since.assign(static_cast<size_t>(n_sg), -1.0);
    oc_since.assign(static_cast<size_t>(n_branches), -1.0);
    flt_iso_since = -1.0;
    flt_iso_done = false;
    trips.clear();
}

bool strands_load_check(const net::NetworkModel& net,
                        const std::vector<char>& mask,
                        const std::vector<int>& sg_online,
                        const std::vector<int>& ibr_online,
                        const std::vector<int>& sg_bus_idx,
                        const std::vector<int>& ibr_bus_idx) {
    const int nb = net.num_buses();
    const int nl = net.num_branches();
    std::vector<int> comp(static_cast<size_t>(nb), -1);
    int nc = 0;

    for (int s = 0; s < nb; ++s) {
        if (comp[static_cast<size_t>(s)] >= 0) continue;
        std::vector<int> stack(1, s);
        comp[static_cast<size_t>(s)] = nc;
        while (!stack.empty()) {
            const int u = stack.back();
            stack.pop_back();
            const int uid = net.buses[static_cast<size_t>(u)].ext_id;
            for (int k = 0; k < nl; ++k) {
                if (mask[static_cast<size_t>(k)]) continue;
                const auto& br = net.branches[static_cast<size_t>(k)];
                if (br.status == 0) continue;
                int other_ext = -1;
                if (br.from_ext == uid) other_ext = br.to_ext;
                else if (br.to_ext == uid) other_ext = br.from_ext;
                else continue;
                const int v2 = net.find_bus_index(other_ext);
                if (v2 >= 0 && comp[static_cast<size_t>(v2)] < 0) {
                    comp[static_cast<size_t>(v2)] = nc;
                    stack.push_back(v2);
                }
            }
        }
        ++nc;
    }

    std::vector<char> has_gen(static_cast<size_t>(nc), 0);
    for (size_t k = 0; k < sg_online.size(); ++k) {
        if (sg_online[k] && sg_bus_idx[k] >= 0) {
            has_gen[static_cast<size_t>(comp[static_cast<size_t>(sg_bus_idx[k])])] = 1;
        }
    }
    for (size_t q = 0; q < ibr_online.size(); ++q) {
        if (ibr_online[q] && ibr_bus_idx[q] >= 0) {
            has_gen[static_cast<size_t>(comp[static_cast<size_t>(ibr_bus_idx[q])])] = 1;
        }
    }

    for (int b = 0; b < nb; ++b) {
        const auto& bs = net.buses[static_cast<size_t>(b)];
        if (std::fabs(bs.p_load_pu) > 1e-9 || std::fabs(bs.q_load_pu) > 1e-9) {
            if (!has_gen[static_cast<size_t>(comp[static_cast<size_t>(b)])]) {
                return true;
            }
        }
    }
    return false;
}

void evaluate_protection_relays(double t_now,
                                const ProtectionConfig& cfg,
                                const net::NetworkModel& net,
                                const dev::DeviceRuntimeAllocation& alloc,
                                const std::vector<double>& xs,
                                const std::vector<double>& ys,
                                const std::vector<int>& sg_online,
                                const std::vector<int>& ibr_online,
                                bool fault_active,
                                int fault_bus_idx,
                                std::vector<char>& br_open_inout,
                                int& n_branch_open_inout,
                                ProtectionState& state,
                                ProtectionStepActions& actions_out) {
    actions_out.sg_trips.clear();
    actions_out.topology_changed = false;

    const bool any_enabled = (cfg.uv_pu > 0.0) || (cfg.oc_pu > 0.0) ||
                             (cfg.us_pu > 0.0) || (cfg.os_pu > 0.0) ||
                             (cfg.fault_iso_v_pu > 0.0);
    if (!any_enabled) return;

    std::vector<int> sg_bidx(static_cast<size_t>(alloc.n_sg));
    for (int k = 0; k < alloc.n_sg; ++k) sg_bidx[static_cast<size_t>(k)] = alloc.sgs[static_cast<size_t>(k)].bus_idx;
    std::vector<int> ibr_bidx(static_cast<size_t>(alloc.n_ibr));
    for (int q = 0; q < alloc.n_ibr; ++q) ibr_bidx[static_cast<size_t>(q)] = alloc.ibrs[static_cast<size_t>(q)].bus_idx;

    // R1: bounded undervoltage on each SG bus
    if (cfg.uv_pu > 0.0) {
        for (int k = 0; k < alloc.n_sg; ++k) {
            if (!sg_online[static_cast<size_t>(k)]) {
                state.uv_since[static_cast<size_t>(k)] = -1.0;
                continue;
            }
            const int bb = sg_bidx[static_cast<size_t>(k)];
            const double vm = std::hypot(ys[static_cast<size_t>(2 * bb)], ys[static_cast<size_t>(2 * bb + 1)]);
            if (vm < cfg.uv_pu) {
                if (state.uv_since[static_cast<size_t>(k)] < 0.0) {
                    state.uv_since[static_cast<size_t>(k)] = t_now;
                } else if (t_now - state.uv_since[static_cast<size_t>(k)] >= cfg.uv_t_s) {
                    actions_out.sg_trips.push_back({k, "relay_uv"});
                    state.uv_since[static_cast<size_t>(k)] = -1.0;
                    state.trips.push_back({t_now, 1, k, vm});
                }
            } else {
                state.uv_since[static_cast<size_t>(k)] = -1.0;
            }
        }
    }

    // R4: backup underspeed / overspeed protection on SG rotor omega
    if (cfg.us_pu > 0.0 || cfg.os_pu > 0.0) {
        for (int k = 0; k < alloc.n_sg; ++k) {
            if (!sg_online[static_cast<size_t>(k)]) {
                state.us_since[static_cast<size_t>(k)] = -1.0;
                state.os_since[static_cast<size_t>(k)] = -1.0;
                continue;
            }
            const double speed = xs[static_cast<size_t>(alloc.sgs[static_cast<size_t>(k)].state_offset + 1)];
            bool tripped = false;
            if (cfg.us_pu > 0.0 && speed < cfg.us_pu) {
                if (state.us_since[static_cast<size_t>(k)] < 0.0) {
                    state.us_since[static_cast<size_t>(k)] = t_now;
                } else if (t_now - state.us_since[static_cast<size_t>(k)] >= cfg.us_t_s) {
                    actions_out.sg_trips.push_back({k, "relay_us"});
                    state.trips.push_back({t_now, 5, k, speed});
                    tripped = true;
                }
            } else {
                state.us_since[static_cast<size_t>(k)] = -1.0;
            }
            if (!tripped && cfg.os_pu > 0.0 && speed > cfg.os_pu) {
                if (state.os_since[static_cast<size_t>(k)] < 0.0) {
                    state.os_since[static_cast<size_t>(k)] = t_now;
                } else if (t_now - state.os_since[static_cast<size_t>(k)] >= cfg.os_t_s) {
                    actions_out.sg_trips.push_back({k, "relay_os"});
                    state.trips.push_back({t_now, 6, k, speed});
                    tripped = true;
                }
            } else if (!tripped) {
                state.os_since[static_cast<size_t>(k)] = -1.0;
            }
            if (tripped) {
                state.us_since[static_cast<size_t>(k)] = -1.0;
                state.os_since[static_cast<size_t>(k)] = -1.0;
            }
        }
    }

    const int nl = net.num_branches();
    // R3: faulted-zone isolation (before overcurrent)
    if (cfg.fault_iso_v_pu > 0.0 && fault_active && fault_bus_idx >= 0 && !state.flt_iso_done) {
        const double vm_f = std::hypot(ys[static_cast<size_t>(2 * fault_bus_idx)],
                                       ys[static_cast<size_t>(2 * fault_bus_idx + 1)]);
        if (vm_f < cfg.fault_iso_v_pu) {
            if (state.flt_iso_since < 0.0) {
                state.flt_iso_since = t_now;
            } else if (t_now - state.flt_iso_since >= cfg.fault_iso_delay_s) {
                const int fid_f = net.buses[static_cast<size_t>(fault_bus_idx)].ext_id;
                for (int k = 0; k < nl; ++k) {
                    if (br_open_inout[static_cast<size_t>(k)]) continue;
                    const auto& br = net.branches[static_cast<size_t>(k)];
                    if (br.status == 0) continue;
                    if (br.from_ext != fid_f && br.to_ext != fid_f) continue;
                    std::vector<char> cand = br_open_inout;
                    cand[static_cast<size_t>(k)] = 1;
                    if (strands_load_check(net, cand, sg_online, ibr_online, sg_bidx, ibr_bidx)) continue;
                    br_open_inout[static_cast<size_t>(k)] = 1;
                    ++n_branch_open_inout;
                    state.trips.push_back({t_now, 4, k + 1, vm_f});
                    actions_out.topology_changed = true;
                }
                state.flt_iso_since = -1.0;
                state.flt_iso_done = true;
            }
        } else {
            state.flt_iso_since = -1.0;
        }
    }

    // R2: definite-time overcurrent on each live branch
    if (cfg.oc_pu > 0.0) {
        for (int k = 0; k < nl; ++k) {
            if (br_open_inout[static_cast<size_t>(k)]) {
                state.oc_since[static_cast<size_t>(k)] = -1.0;
                continue;
            }
            const auto& br = net.branches[static_cast<size_t>(k)];
            if (br.status == 0) continue;
            const int i = net.find_bus_index(br.from_ext);
            const int j = net.find_bus_index(br.to_ext);
            if (i < 0 || j < 0) continue;

            const double tap = (br.tap_ratio == 0.0) ? 1.0 : br.tap_ratio;
            const std::complex<double> a(tap * std::cos(br.shift_deg * kDeg2Rad),
                                         tap * std::sin(br.shift_deg * kDeg2Rad));
            const std::complex<double> yser = 1.0 / std::complex<double>(br.r_pu, br.x_pu);
            const std::complex<double> vi_c(ys[static_cast<size_t>(2 * i)], ys[static_cast<size_t>(2 * i + 1)]);
            const std::complex<double> vj_c(ys[static_cast<size_t>(2 * j)], ys[static_cast<size_t>(2 * j + 1)]);
            const std::complex<double> Iij = yser / (a * std::conj(a)) * vi_c - yser / std::conj(a) * vj_c;
            const double imag = std::abs(Iij);

            if (imag > cfg.oc_pu) {
                if (state.oc_since[static_cast<size_t>(k)] < 0.0) {
                    state.oc_since[static_cast<size_t>(k)] = t_now;
                } else if (t_now - state.oc_since[static_cast<size_t>(k)] >= cfg.oc_delay_s) {
                    std::vector<char> cand = br_open_inout;
                    cand[static_cast<size_t>(k)] = 1;
                    if (strands_load_check(net, cand, sg_online, ibr_online, sg_bidx, ibr_bidx)) {
                        state.oc_since[static_cast<size_t>(k)] = -1.0;
                        continue;
                    }
                    br_open_inout[static_cast<size_t>(k)] = 1;
                    ++n_branch_open_inout;
                    state.oc_since[static_cast<size_t>(k)] = -1.0;
                    state.trips.push_back({t_now, 2, k + 1, imag});
                    actions_out.topology_changed = true;

                    if (cfg.oc_isolate) {
                        for (int k2 = 0; k2 < nl; ++k2) {
                            if (k2 == k || br_open_inout[static_cast<size_t>(k2)]) continue;
                            const auto& br2 = net.branches[static_cast<size_t>(k2)];
                            if (br2.status == 0) continue;
                            if (br2.from_ext == br.from_ext || br2.to_ext == br.from_ext ||
                                br2.from_ext == br.to_ext || br2.to_ext == br.to_ext) {
                                std::vector<char> cand2 = br_open_inout;
                                cand2[static_cast<size_t>(k2)] = 1;
                                if (strands_load_check(net, cand2, sg_online, ibr_online, sg_bidx, ibr_bidx)) continue;
                                br_open_inout[static_cast<size_t>(k2)] = 1;
                                ++n_branch_open_inout;
                                state.trips.push_back({t_now, 3, k2 + 1, -1.0});
                                actions_out.topology_changed = true;
                            }
                        }
                    }
                }
            } else {
                state.oc_since[static_cast<size_t>(k)] = -1.0;
            }
        }
    }
}

} // namespace gfl::obs
