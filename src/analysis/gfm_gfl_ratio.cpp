#include "analysis/gfm_gfl_ratio.h"

#include "engine/simulation_session.h"
#include "methods/fixed_mode_method.h"
#include "network/json_reader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace gfl::analysis {

namespace {

constexpr double kRadToDeg = 57.2957795130823208768;

RatioPointResult evaluate_case_devices_point(const net::NetworkModel& base_net,
                                             const dev::CaseDevices& split_devs,
                                             const StudyConfig& study_cfg,
                                             const std::string& label,
                                             double rho_gfm_pct,
                                             double k_z,
                                             bool run_m2_transient,
                                             int trip_sg_idx) {
    RatioPointResult res;
    res.label = label;
    res.rho_gfm_pct = rho_gfm_pct;
    res.k_z = k_z;
    for (const auto& d : split_devs.ibrs) {
        if (d.initial_mode == IbrMode::GFM) {
            ++res.n_gfm;
            res.gfm_mva_total += d.rating_mva;
        } else {
            ++res.n_gfl;
            res.gfl_mva_total += d.rating_mva;
        }
    }

    // M1: post-trip rotational equilibrium + quotient SSSA + PCC SCR
    const BoundarySssaOutcome m1 = evaluate_post_trip_boundary_sssa(
        base_net, split_devs, study_cfg.pf, k_z, trip_sg_idx,
        study_cfg.ratio_study.zeta_target_pct, study_cfg.method.scr_screening.scr_star);
    res.m1_valid = m1.sssa_valid;
    res.m1_passed = m1.m1_passed;
    res.zeta_min_pct = m1.zeta_min_pct;
    res.re_max = m1.re_max;
    res.f_crit_hz = m1.f_crit_hz;
    res.scr_min_gfl = m1.scr_min_gfl;
    res.scr_mean_gfl = m1.scr_mean_gfl;
    res.m1_max_residual = m1.max_residual;
    res.m1_fail_reason = m1.fail_reason;

    if (!run_m2_transient) return res;

    // M2: standalone fixed-mode first-swing transient simulation (GfmFamily::Independent)
    res.m2_ran = true;
    const net::NetworkModel scaled_net = (std::fabs(k_z - 1.0) > 1e-12)
                                             ? scale_network_branches_kz(base_net, k_z)
                                             : base_net;
    StudyConfig m2_cfg = study_cfg;
    m2_cfg.method.name = "fixed";
    m2_cfg.method.gfm_family = GfmFamily::Independent;
    m2_cfg.method.release.enabled = false;
    m2_cfg.method.redispatch.enabled = false;
    m2_cfg.method.recovery.enabled = false;
    m2_cfg.method.freq_restore.gfm_enabled = false;
    m2_cfg.method.freq_restore.sg_enabled = false;
    m2_cfg.solver.dt_s = study_cfg.ratio_study.dt_s;
    const double t_trip = study_cfg.ratio_study.event_t_s;
    const double t_end = t_trip + study_cfg.ratio_study.observe_s;
    m2_cfg.solver.t_end_s = t_end;
    m2_cfg.solver.save_every_k_steps = std::max(1, study_cfg.solver.save_every_k_steps);
    m2_cfg.events.clear();
    if (!study_cfg.events.empty()) {
        m2_cfg.events = study_cfg.events;
    } else {
        ScheduledEvent ev;
        ev.t_s = t_trip;
        ev.kind = EventKind::SgTrip;
        ev.device_index = trip_sg_idx;
        m2_cfg.events.push_back(ev);
    }

    methods::FixedModeMethod fixed_method;
    engine::SimulationSession sess;
    std::string err;
    if (!sess.init(scaled_net, split_devs, m2_cfg, &fixed_method, "", &err)) {
        return res;
    }
    sess.run_to(t_end);
    res.m2_converged = sess.converged();
    res.last_accepted_t_s = sess.state().t_s;

    // Compute unwrapped pairwise rotor/IBR angle excursion (without re-wrapping), tail V/f coverage, v_min, and J_GFM
    const auto& traj = sess.trajectory();
    const size_t nrows = traj.num_rows();
    const int nsg = traj.n_sg;
    const int nb = traj.n_bus;
    const int nibr = traj.n_ibr;
    const int n_units = nsg + nibr;

    std::vector<int> unit_active(static_cast<size_t>(n_units), 0);
    for (int k = 0; k < nsg; ++k) {
        if (k != trip_sg_idx && sess.allocation().sgs[static_cast<size_t>(k)].spec.initial_online) {
            unit_active[static_cast<size_t>(k)] = 1;
        }
    }
    for (int q = 0; q < nibr; ++q) {
        if (sess.allocation().ibrs[static_cast<size_t>(q)].spec.initial_online != 0) {
            unit_active[static_cast<size_t>(nsg + q)] = 1;
        }
    }
    for (const auto& ev : m2_cfg.events) {
        if (ev.kind == EventKind::SgTrip) {
            int sd = ev.device_index;
            if (sd < 0 || sd >= nsg) {
                for (int k = 0; k < nsg; ++k) {
                    const auto& sg = sess.allocation().sgs[static_cast<size_t>(k)];
                    if ((!ev.device_id.empty() && sg.spec.id == ev.device_id) ||
                        (ev.bus_ext > 0 && sg.spec.bus_ext == ev.bus_ext)) {
                        sd = k;
                        break;
                    }
                }
            }
            if (sd >= 0 && sd < nsg) unit_active[static_cast<size_t>(sd)] = 0;
        } else if (ev.kind == EventKind::IbrTrip) {
            int iq = ev.device_index;
            if (iq < 0 || iq >= nibr) {
                for (int q = 0; q < nibr; ++q) {
                    const auto& ibr = sess.allocation().ibrs[static_cast<size_t>(q)];
                    if ((!ev.device_id.empty() && ibr.spec.id == ev.device_id) ||
                        (ev.bus_ext > 0 && ibr.spec.bus_ext == ev.bus_ext)) {
                        iq = q;
                        break;
                    }
                }
            }
            if (iq >= 0 && iq < nibr) unit_active[static_cast<size_t>(nsg + iq)] = 0;
        }
    }

    // Sample pre-trip baseline angles at the last row with t <= t_trip (or row 0 fallback)
    std::vector<double> ang0(static_cast<size_t>(n_units), 0.0);
    bool have_pretrip_ref = false;
    auto read_row_angles = [&](size_t r, std::vector<double>& out_ang) {
        for (int k = 0; k < nsg; ++k) {
            out_ang[static_cast<size_t>(k)] = traj.sg_delta[r * static_cast<size_t>(nsg) + static_cast<size_t>(k)];
        }
        for (int q = 0; q < nibr; ++q) {
            out_ang[static_cast<size_t>(nsg + q)] = traj.ibr_angle[r * static_cast<size_t>(nibr) + static_cast<size_t>(q)];
        }
    };
    if (nrows > 0 && n_units > 0) {
        read_row_angles(0, ang0);
        for (size_t r = 0; r < nrows; ++r) {
            if (traj.t_s[r] <= t_trip + 1e-12) {
                read_row_angles(r, ang0);
                have_pretrip_ref = true;
            } else {
                break;
            }
        }
    }

    double vmin = 1e300;
    double dth_swing = 0.0;
    double dth_obs = 0.0;
    double jgfm = 0.0;
    double good_dt = 0.0;
    const double t_fs_end = t_trip + study_cfg.ratio_study.first_swing_s;
    const double t_tail_start = std::max(t_trip, t_end - std::min(5.0, study_cfg.ratio_study.observe_s));
    const double tail_len = t_end - t_tail_start;
    std::vector<double> ang_cur(static_cast<size_t>(n_units), 0.0);

    for (size_t r = 0; r < nrows; ++r) {
        const double t = traj.t_s[r];
        const double t_next = (r + 1 < nrows) ? traj.t_s[r + 1] : res.last_accepted_t_s;
        const double dt_clip = std::max(0.0, std::min(t_next, t_end) - std::max(t, t_tail_start));
        if (dt_clip > 0.0) {
            bool vf_ok = std::isfinite(traj.f_sys_hz[r]) &&
                         traj.f_sys_hz[r] >= 59.5 && traj.f_sys_hz[r] <= 60.5;
            if (vf_ok) {
                for (int b = 0; b < nb; ++b) {
                    const double vm = traj.bus_v_mag[r * static_cast<size_t>(nb) + static_cast<size_t>(b)];
                    if (!std::isfinite(vm) || vm < 0.90 || vm > 1.10) {
                        vf_ok = false;
                        break;
                    }
                }
            }
            if (vf_ok) good_dt += dt_clip;
        }

        if (t <= t_trip + 1e-12) {
            if (!have_pretrip_ref && n_units > 0) {
                read_row_angles(r, ang0);
                have_pretrip_ref = true;
            }
            continue;
        }
        if (!have_pretrip_ref && n_units > 0) {
            read_row_angles(r, ang0);
            have_pretrip_ref = true;
        }

        for (int b = 0; b < nb; ++b) {
            vmin = std::min(vmin, traj.bus_v_mag[r * static_cast<size_t>(nb) + static_cast<size_t>(b)]);
        }
        for (int q = 0; q < nibr; ++q) {
            if (traj.ibr_mode[r * static_cast<size_t>(nibr) + static_cast<size_t>(q)] == static_cast<int>(IbrMode::GFM)) {
                const double id = traj.ibr_id[r * static_cast<size_t>(nibr) + static_cast<size_t>(q)];
                const double iq = traj.ibr_iq[r * static_cast<size_t>(nibr) + static_cast<size_t>(q)];
                const double imax = std::max(1e-6, sess.allocation().ibrs[static_cast<size_t>(q)].resolved_params.Imax);
                jgfm = std::max(jgfm, std::hypot(id, iq) / imax);
            }
        }

        if (n_units > 0) {
            read_row_angles(r, ang_cur);
        }
        double max_pair_deg = 0.0;
        int n_act = 0;
        for (int u1 = 0; u1 < n_units; ++u1) {
            if (!unit_active[static_cast<size_t>(u1)]) continue;
            ++n_act;
            const double d1 = ang_cur[static_cast<size_t>(u1)] - ang0[static_cast<size_t>(u1)];
            for (int u2 = u1 + 1; u2 < n_units; ++u2) {
                if (!unit_active[static_cast<size_t>(u2)]) continue;
                const double d2 = ang_cur[static_cast<size_t>(u2)] - ang0[static_cast<size_t>(u2)];
                max_pair_deg = std::max(max_pair_deg, std::fabs(d1 - d2) * kRadToDeg);
            }
        }
        if (n_act == 1) {
            for (int u = 0; u < n_units; ++u) {
                if (unit_active[static_cast<size_t>(u)]) {
                    max_pair_deg = std::max(max_pair_deg,
                        std::fabs(ang_cur[static_cast<size_t>(u)] - ang0[static_cast<size_t>(u)]) * kRadToDeg);
                }
            }
        }
        if (t <= t_fs_end + 1e-12) dth_swing = std::max(dth_swing, max_pair_deg);
        dth_obs = std::max(dth_obs, max_pair_deg);
    }

    res.service_coverage = (tail_len > 0.0) ? std::clamp(good_dt / tail_len, 0.0, 1.0) : 0.0;
    res.v_min_pu = (vmin < 1e299) ? vmin : 0.0;
    res.dtheta_first_swing_deg = dth_swing;
    res.dtheta_observe_deg = dth_obs;
    res.j_gfm_peak = jgfm;
    res.m2_passed = res.m2_converged &&
                    (res.service_coverage >= study_cfg.ratio_study.service_coverage_min) &&
                    (res.dtheta_observe_deg <= study_cfg.ratio_study.angle_limit_deg);
    return res;
}

} // namespace

RatioPointResult evaluate_fixed_share_point(const net::NetworkModel& base_net,
                                            const dev::CaseDevices& base_devs,
                                            const StudyConfig& study_cfg,
                                            double rho_gfm_pct,
                                            double k_z,
                                            bool run_m2_transient,
                                            int trip_sg_idx) {
    const net::NetworkModel scaled_net = (std::fabs(k_z - 1.0) > 1e-12)
                                             ? scale_network_branches_kz(base_net, k_z)
                                             : base_net;
    net::PfResult pf;
    if (net::solve_power_flow(scaled_net, study_cfg.pf, pf) != OK || !pf.converged) {
        RatioPointResult bad;
        bad.rho_gfm_pct = rho_gfm_pct;
        bad.k_z = k_z;
        return bad;
    }

    dev::CaseDevices split_devs;
    PortSplitSummary split_sum;
    std::string err;
    if (!split_ibr_ports_uniform(scaled_net, pf, base_devs, rho_gfm_pct / 100.0, split_devs, split_sum, err)) {
        RatioPointResult bad;
        bad.rho_gfm_pct = rho_gfm_pct;
        bad.k_z = k_z;
        return bad;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "rho_%.2f_kz_%.4f", rho_gfm_pct, k_z);
    return evaluate_case_devices_point(base_net, split_devs, study_cfg, buf,
                                       rho_gfm_pct, k_z, run_m2_transient, trip_sg_idx);
}

bool run_gfm_gfl_ratio_study(const net::NetworkModel& base_net,
                             const dev::CaseDevices& base_devs,
                             const StudyConfig& study_cfg,
                             const std::string& out_dir,
                             RatioStudyReport& report_out,
                             std::string& err_out) {
    report_out = RatioStudyReport{};
    const auto& rs = study_cfg.ratio_study;

    int trip_sg_idx = 0;
    for (const auto& ev : study_cfg.events) {
        if (ev.kind != EventKind::SgTrip) continue;
        if (ev.device_index >= 0 && ev.device_index < static_cast<int>(base_devs.sgs.size())) {
            trip_sg_idx = ev.device_index;
            break;
        }
        if (!ev.device_id.empty()) {
            bool matched = false;
            for (size_t k = 0; k < base_devs.sgs.size(); ++k) {
                if (base_devs.sgs[k].id == ev.device_id) {
                    trip_sg_idx = static_cast<int>(k);
                    matched = true;
                    break;
                }
            }
            if (matched) break;
        }
        if (ev.bus_ext > 0) {
            bool matched = false;
            for (size_t k = 0; k < base_devs.sgs.size(); ++k) {
                if (base_devs.sgs[k].bus_ext == ev.bus_ext) {
                    trip_sg_idx = static_cast<int>(k);
                    matched = true;
                    break;
                }
            }
            if (matched) break;
        }
    }

    std::vector<double> shares = rs.shares_pct;
    if (shares.empty()) shares = {0.0, 10.0, 20.0, 50.0, 100.0};
    std::vector<double> kz_list = rs.k_z_grid;
    if (kz_list.empty()) kz_list = {1.0};

    dev::CaseDevices effective_devs = base_devs;
    if (rs.uniform_total_ibr_mva > 0.0) {
        effective_devs.uniform_total_ibr_mva = rs.uniform_total_ibr_mva;
        for (auto& ibr : effective_devs.ibrs) {
            ibr.rating_rule = dev::IbrRatingRule::UniformTotal;
        }
    }

    if (rs.mode == "discrete_subsets") {
        const int n_ibr = static_cast<int>(effective_devs.ibrs.size());
        if (n_ibr <= 0 || n_ibr > 12) {
            err_out = "discrete_subsets requires 1 <= n_ibr <= 12.";
            return false;
        }
        const int total_masks = (1 << n_ibr);
        for (double kz : kz_list) {
            for (int mask = 0; mask < total_masks; ++mask) {
                std::vector<int> vm(static_cast<size_t>(n_ibr), 0);
                double gfm_mva = 0.0, tot_mva = 0.0;
                for (int q = 0; q < n_ibr; ++q) {
                    vm[static_cast<size_t>(q)] = (mask >> q) & 1;
                    if (vm[static_cast<size_t>(q)]) gfm_mva += effective_devs.ibrs[static_cast<size_t>(q)].rating_mva;
                    tot_mva += effective_devs.ibrs[static_cast<size_t>(q)].rating_mva;
                }
                dev::CaseDevices dsub;
                apply_discrete_gfm_mask(effective_devs, vm, dsub);
                const double pct = (tot_mva > 0.0) ? (100.0 * gfm_mva / tot_mva) : 0.0;
                char lbl[64];
                std::snprintf(lbl, sizeof(lbl), "mask_%03d_kz_%.3f", mask, kz);
                report_out.points.push_back(evaluate_case_devices_point(
                    base_net, dsub, study_cfg, lbl, pct, kz, true, trip_sg_idx));
            }
        }
    } else {
        std::vector<std::pair<double, double>> jobs;
        for (double kz : kz_list) {
            for (double pct : shares) {
                jobs.emplace_back(kz, pct);
            }
        }
        report_out.points.resize(jobs.size());
        StudyConfig local_cfg = study_cfg;
        local_cfg.solver.omp_threads = (jobs.size() > 1) ? 1 : std::max(study_cfg.solver.omp_threads, 4);
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic) if(jobs.size() > 1)
#endif
        for (int idx = 0; idx < static_cast<int>(jobs.size()); ++idx) {
            const auto& job = jobs[static_cast<size_t>(idx)];
            report_out.points[static_cast<size_t>(idx)] = evaluate_fixed_share_point(
                base_net, effective_devs, local_cfg, job.second, job.first, true, trip_sg_idx);
        }
    }

    if (rs.find_critical_scr && rs.k_z_bracket_max > rs.k_z_bracket_min) {
        for (double pct : shares) {
            CriticalScrBracket br;
            br.rho_gfm_pct = pct;

            auto bisect_crit = [&](bool use_m2, bool& found_out, double& kz_crit_out, double& scr_crit_out) {
                found_out = false;
                const double kz_lo = rs.k_z_bracket_min;
                const double kz_hi = rs.k_z_bracket_max;
                const auto r_lo = evaluate_fixed_share_point(base_net, effective_devs, study_cfg, pct, kz_lo, use_m2, trip_sg_idx);
                const auto r_hi = evaluate_fixed_share_point(base_net, effective_devs, study_cfg, pct, kz_hi, use_m2, trip_sg_idx);
                const bool pass_lo = use_m2 ? r_lo.m2_passed : (r_lo.m1_valid && r_lo.m1_passed);
                const bool pass_hi = use_m2 ? r_hi.m2_passed : (r_hi.m1_valid && r_hi.m1_passed);
                if (!pass_lo || pass_hi) return;
                double a = kz_lo, b = kz_hi;
                double scr_best = r_lo.scr_min_gfl;
                for (int it = 0; it < 20; ++it) {
                    if ((b - a) <= rs.scr_rel_tol * std::max(1.0, a)) break;
                    const double mid = 0.5 * (a + b);
                    const auto rm = evaluate_fixed_share_point(base_net, effective_devs, study_cfg, pct, mid, use_m2, trip_sg_idx);
                    const bool ok = use_m2 ? rm.m2_passed : (rm.m1_valid && rm.m1_passed);
                    if (ok) {
                        a = mid;
                        if (rm.scr_min_gfl > 0.0) scr_best = rm.scr_min_gfl;
                    } else {
                        b = mid;
                    }
                }
                found_out = true;
                kz_crit_out = 0.5 * (a + b);
                scr_crit_out = scr_best;
            };

            bisect_crit(false, br.found_m1_boundary, br.m1_crit_k_z, br.m1_crit_scr_min);
            bisect_crit(true, br.found_m2_boundary, br.m2_crit_k_z, br.m2_crit_scr_min);
            report_out.critical_scr.push_back(br);
        }
    }

    if (!out_dir.empty()) {
        if (!write_ratio_report_files(out_dir, report_out, err_out)) return false;
    }
    return true;
}

bool write_ratio_report_files(const std::string& out_dir,
                              const RatioStudyReport& report,
                              std::string& err_out) {
    const std::string csv_path = out_dir + "/gfm_gfl_ratio_summary.csv";
    std::FILE* csv = std::fopen(csv_path.c_str(), "wb");
    if (!csv) {
        err_out = "Unable to write " + csv_path;
        return false;
    }
    std::fprintf(csv, "label,rho_gfm_pct,k_z,n_gfm,n_gfl,gfm_mva,gfl_mva,"
                      "m1_valid,m1_passed,zeta_min_pct,re_max,f_crit_hz,scr_min_gfl,scr_mean_gfl,"
                      "m2_ran,m2_converged,m2_passed,dtheta_first_swing_deg,dtheta_observe_deg,"
                      "service_coverage,last_accepted_t_s,v_min_pu,j_gfm_peak\n");
    for (const auto& p : report.points) {
        std::fprintf(csv, "%s,%.4f,%.6f,%d,%d,%.4f,%.4f,%d,%d,%.6f,%.8g,%.6f,%.6f,%.6f,%d,%d,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n",
                     p.label.c_str(), p.rho_gfm_pct, p.k_z, p.n_gfm, p.n_gfl,
                     p.gfm_mva_total, p.gfl_mva_total,
                     p.m1_valid ? 1 : 0, p.m1_passed ? 1 : 0,
                     p.zeta_min_pct, p.re_max, p.f_crit_hz, p.scr_min_gfl, p.scr_mean_gfl,
                     p.m2_ran ? 1 : 0, p.m2_converged ? 1 : 0, p.m2_passed ? 1 : 0,
                     p.dtheta_first_swing_deg, p.dtheta_observe_deg,
                     p.service_coverage, p.last_accepted_t_s, p.v_min_pu, p.j_gfm_peak);
    }
    std::fclose(csv);

    const std::string json_path = out_dir + "/gfm_gfl_ratio_results.json";
    std::FILE* jf = std::fopen(json_path.c_str(), "wb");
    if (!jf) {
        err_out = "Unable to write " + json_path;
        return false;
    }
    std::fprintf(jf, "{\n  \"points\": [\n");
    for (size_t i = 0; i < report.points.size(); ++i) {
        const auto& p = report.points[i];
        std::fprintf(jf,
            "    {\"label\": \"%s\", \"rho_gfm_pct\": %.4f, \"k_z\": %.6f, "
            "\"m1_valid\": %s, \"m1_passed\": %s, \"zeta_min_pct\": %.6f, \"scr_min_gfl\": %.6f, "
            "\"m2_converged\": %s, \"m2_passed\": %s, \"dtheta_observe_deg\": %.6f, "
            "\"service_coverage\": %.6f, \"v_min_pu\": %.6f, \"j_gfm_peak\": %.6f}%s\n",
            net::json_escape(p.label).c_str(), p.rho_gfm_pct, p.k_z,
            p.m1_valid ? "true" : "false", p.m1_passed ? "true" : "false",
            p.zeta_min_pct, p.scr_min_gfl,
            p.m2_converged ? "true" : "false", p.m2_passed ? "true" : "false",
            p.dtheta_observe_deg, p.service_coverage, p.v_min_pu, p.j_gfm_peak,
            (i + 1 < report.points.size()) ? "," : "");
    }
    std::fprintf(jf, "  ],\n  \"critical_scr\": [\n");
    for (size_t i = 0; i < report.critical_scr.size(); ++i) {
        const auto& c = report.critical_scr[i];
        std::fprintf(jf,
            "    {\"rho_gfm_pct\": %.4f, \"found_m1_boundary\": %s, \"m1_crit_k_z\": %.6f, \"m1_crit_scr_min\": %.6f, "
            "\"found_m2_boundary\": %s, \"m2_crit_k_z\": %.6f, \"m2_crit_scr_min\": %.6f}%s\n",
            c.rho_gfm_pct, c.found_m1_boundary ? "true" : "false", c.m1_crit_k_z, c.m1_crit_scr_min,
            c.found_m2_boundary ? "true" : "false", c.m2_crit_k_z, c.m2_crit_scr_min,
            (i + 1 < report.critical_scr.size()) ? "," : "");
    }
    std::fprintf(jf, "  ]\n}\n");
    std::fclose(jf);
    return true;
}

} // namespace gfl::analysis
