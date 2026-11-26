#include "engine/telemetry_writer.h"

#include "devices/ibr_dual.h"

#include <cmath>
#include <complex>
#include <filesystem>

namespace gfl::engine {

namespace {
constexpr double kTwoPi = 6.28318530717958647693;

const char* mode_int_label(IbrMode m) {
    return (m == IbrMode::GFM) ? "1" : (m == IbrMode::Tripped ? "2" : "0");
}

std::string json_esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}
} // namespace

void TrajectoryBuffer::clear(int nb, int nsg, int nibr) {
    n_bus = nb;
    n_sg = nsg;
    n_ibr = nibr;
    t_s.clear();
    sample_idx.clear();
    sg_delta.clear();
    sg_omega.clear();
    sg_online.clear();
    bus_v_mag.clear();
    bus_v_ang_rad.clear();
    ibr_id.clear();
    ibr_iq.clear();
    ibr_vdc.clear();
    ibr_idc.clear();
    ibr_wpll.clear();
    ibr_wvsg.clear();
    ibr_angle.clear();
    ibr_online.clear();
    ibr_mode.clear();
    f_sys_hz.clear();
    rocof_hz_s.clear();
    v_min_pu.clear();
    q_fail.clear();
}

TelemetryWriter::~TelemetryWriter() {
    close_files();
}

void TelemetryWriter::close_files() {
    if (traj_fp_) { std::fclose(traj_fp_); traj_fp_ = nullptr; }
    if (mode_fp_) { std::fclose(mode_fp_); mode_fp_ = nullptr; }
    if (sev_fp_) { std::fclose(sev_fp_); sev_fp_ = nullptr; }
}

bool TelemetryWriter::open_outputs(const std::string& out_dir,
                                   const StudyConfig& cfg,
                                   const net::NetworkModel& net,
                                   const dev::DeviceRuntimeAllocation& alloc,
                                   bool /*has_kundur6*/,
                                   std::string& err_out) {
    close_files();
    out_dir_ = out_dir;
    buf_.clear(alloc.n_bus, alloc.n_sg, alloc.n_ibr);

    if (out_dir.empty()) return true;
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    const std::string tpath = (std::filesystem::path(out_dir) / "traj_stage2.csv").string();
    traj_fp_ = std::fopen(tpath.c_str(), "wb");
    if (!traj_fp_) {
        err_out = "Unable to open trajectory output: " + tpath;
        return false;
    }

    std::fprintf(traj_fp_, "t,sample_idx");
    for (const auto& sg : alloc.sgs) {
        std::fprintf(traj_fp_, ",delta_%s,omega_%s", sg.spec.id.c_str(), sg.spec.id.c_str());
    }
    for (int b = 0; b < net.num_buses(); ++b) {
        std::fprintf(traj_fp_, ",bus_voltage_bus%d", net.buses[static_cast<size_t>(b)].ext_id);
    }
    for (int b = 0; b < net.num_buses(); ++b) {
        std::fprintf(traj_fp_, ",bus_angle_bus%d", net.buses[static_cast<size_t>(b)].ext_id);
    }
    for (const auto& sg : alloc.sgs) {
        std::fprintf(traj_fp_, ",phase_error_%s", sg.spec.id.c_str());
    }
    for (const auto& ibr : alloc.ibrs) {
        const char* id = ibr.spec.id.c_str();
        std::fprintf(traj_fp_, ",id_%s,iq_%s,Vdc_%s,Idc_%s,wPLL_%s,wVSG_%s",
                     id, id, id, id, id, id);
    }
    if (cfg.solver.device_trace) {
        for (const auto& sg : alloc.sgs) {
            const char* id = sg.spec.id.c_str();
            std::fprintf(traj_fp_, ",P_%s,Q_%s,Pref_%s,online_%s", id, id, id, id);
            if (sg.spec.model == SgModelType::Kundur6) {
                std::fprintf(traj_fp_, ",agc_trim_%s,Eqpp_dbg_%s,Psv_%s,Pm_%s", id, id, id, id);
            }
        }
        for (const auto& ibr : alloc.ibrs) {
            const char* id = ibr.spec.id.c_str();
            std::fprintf(traj_fp_, ",P_%s,Q_%s,Pref_%s,theta_%s,online_%s", id, id, id, id, id);
        }
    }
    std::fprintf(traj_fp_, "\n");

    const std::string mpath = (std::filesystem::path(out_dir) / "mode_timeline.csv").string();
    mode_fp_ = std::fopen(mpath.c_str(), "wb");
    if (mode_fp_) {
        std::fprintf(mode_fp_, "t,sample_idx");
        for (const auto& ibr : alloc.ibrs) {
            std::fprintf(mode_fp_, ",mode_%s", ibr.spec.id.c_str());
        }
        std::fprintf(mode_fp_, "\n");
    }

    if (cfg.solver.severity_trace) {
        const std::string spath = (std::filesystem::path(out_dir) / "severity_trace.csv").string();
        sev_fp_ = std::fopen(spath.c_str(), "wb");
        if (sev_fp_) {
            std::fprintf(sev_fp_, "t,device_index,mode,S_i,Jv,Jf,Jrocof,Jrocov,f_local\n");
        }
    }
    return true;
}

void TelemetryWriter::record_row(long long step_idx,
                                 const net::NetworkModel& /*net*/,
                                 const dev::DeviceRuntimeAllocation& alloc,
                                 const EngineMutableState& st,
                                 const StudyConfig& cfg,
                                 bool /*has_kundur6*/) {
    buf_.t_s.push_back(st.t_s);
    buf_.sample_idx.push_back(step_idx);
    buf_.f_sys_hz.push_back(st.freq_obs.q_f_sys);
    buf_.rocof_hz_s.push_back(st.freq_obs.q_rocof);
    buf_.v_min_pu.push_back(st.freq_obs.q_vmin);
    buf_.q_fail.push_back(st.freq_obs.q_fail);

    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const double dlt = st.xs[static_cast<size_t>(sg.state_offset)] +
                           static_cast<double>(st.sg_turn[static_cast<size_t>(k)]) * kTwoPi;
        const double w = st.xs[static_cast<size_t>(sg.state_offset + 1)];
        buf_.sg_delta.push_back(dlt);
        buf_.sg_omega.push_back(w);
        buf_.sg_online.push_back(st.sg_online[static_cast<size_t>(k)]);
    }

    for (int b = 0; b < alloc.n_bus; ++b) {
        const double vr = st.ys[static_cast<size_t>(2 * b)];
        const double vi = st.ys[static_cast<size_t>(2 * b + 1)];
        buf_.bus_v_mag.push_back(std::hypot(vr, vi));
        buf_.bus_v_ang_rad.push_back(std::atan2(vi, vr));
    }

    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bo = ibr.state_offset;
        buf_.ibr_id.push_back(st.xs[static_cast<size_t>(bo)]);
        buf_.ibr_iq.push_back(st.xs[static_cast<size_t>(bo + 1)]);
        buf_.ibr_vdc.push_back(st.xs[static_cast<size_t>(bo + 2)]);
        buf_.ibr_idc.push_back(st.xs[static_cast<size_t>(bo + 16)]);
        buf_.ibr_wpll.push_back(st.xs[static_cast<size_t>(bo + 4)]);
        buf_.ibr_wvsg.push_back(st.xs[static_cast<size_t>(bo + 10)]);
        const int ang_slot = (st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) ? 9 : 3;
        const double ibr_ang = st.xs[static_cast<size_t>(bo + ang_slot)] +
                               static_cast<double>(st.ibr_turn[static_cast<size_t>(q)]) * kTwoPi;
        buf_.ibr_angle.push_back(ibr_ang);
        buf_.ibr_online.push_back(st.ibr_online[static_cast<size_t>(q)]);
        buf_.ibr_mode.push_back(static_cast<int>(st.ibr_mode[static_cast<size_t>(q)]));
    }

    if (!traj_fp_) return;

    std::fprintf(traj_fp_, "%.17g,%lld", st.t_s, step_idx);
    const size_t sg_row0 = buf_.sg_delta.size() - static_cast<size_t>(alloc.n_sg);
    for (int k = 0; k < alloc.n_sg; ++k) {
        std::fprintf(traj_fp_, ",%.17g,%.17g",
                     buf_.sg_delta[sg_row0 + static_cast<size_t>(k)],
                     buf_.sg_omega[sg_row0 + static_cast<size_t>(k)]);
    }
    const size_t bus_row0 = buf_.bus_v_mag.size() - static_cast<size_t>(alloc.n_bus);
    for (int b = 0; b < alloc.n_bus; ++b) {
        std::fprintf(traj_fp_, ",%.17g", buf_.bus_v_mag[bus_row0 + static_cast<size_t>(b)]);
    }
    for (int b = 0; b < alloc.n_bus; ++b) {
        std::fprintf(traj_fp_, ",%.17g", buf_.bus_v_ang_rad[bus_row0 + static_cast<size_t>(b)]);
    }
    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const double va = buf_.bus_v_ang_rad[bus_row0 + static_cast<size_t>(sg.bus_idx)];
        double pe = va - st.xs[static_cast<size_t>(sg.state_offset)];
        pe = std::fmod(pe + 3.14159265358979323846, kTwoPi);
        if (pe < 0.0) pe += kTwoPi;
        pe -= 3.14159265358979323846;
        std::fprintf(traj_fp_, ",%.17g", pe);
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const int bo = alloc.ibrs[static_cast<size_t>(q)].state_offset;
        std::fprintf(traj_fp_, ",%.17g,%.17g,%.17g,%.17g,%.17g,%.17g",
                     st.xs[static_cast<size_t>(bo)],
                     st.xs[static_cast<size_t>(bo + 1)],
                     st.xs[static_cast<size_t>(bo + 2)],
                     st.xs[static_cast<size_t>(bo + 16)],
                     st.xs[static_cast<size_t>(bo + 4)],
                     st.xs[static_cast<size_t>(bo + 10)]);
    }

    if (cfg.solver.device_trace) {
        for (int k = 0; k < alloc.n_sg; ++k) {
            const auto& sg = alloc.sgs[static_cast<size_t>(k)];
            const int bb = sg.bus_idx;
            const TerminalPhasor v{st.ys[static_cast<size_t>(2 * bb)],
                                   st.ys[static_cast<size_t>(2 * bb + 1)]};
            double u3[3] = {st.u_sg[static_cast<size_t>(2 * k)],
                            st.u_sg[static_cast<size_t>(2 * k + 1)],
                            st.sg_external_trim[static_cast<size_t>(k)]};
            if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
                u3[1] = st.xs[static_cast<size_t>(sg.exc_state_offset + 1)];
            }
            DeviceRuntimeView rt{st.sg_online[static_cast<size_t>(k)], IbrMode::GFL, u3, 3, {}, 0.0};
            CurrentPhasor ic{};
            const int rc = sg.device->eval_network_current(&st.xs[static_cast<size_t>(sg.state_offset)], v, rt, ic);
            const std::complex<double> pwr =
                std::complex<double>(v.vr, v.vi) * std::conj(std::complex<double>(ic.ir, ic.ii)) * alloc.system_base_mva;
            std::fprintf(traj_fp_, ",%.17g,%.17g,%.17g,%d",
                         rc == OK ? pwr.real() : std::nan(""),
                         rc == OK ? pwr.imag() : std::nan(""),
                         st.u_sg[static_cast<size_t>(2 * k)],
                         st.sg_online[static_cast<size_t>(k)]);
            if (sg.spec.model == SgModelType::Kundur6) {
                const int off = sg.state_offset;
                std::fprintf(traj_fp_, ",%.17g,%.17g,%.17g,%.17g",
                             st.xs[static_cast<size_t>(off + 10)],
                             st.xs[static_cast<size_t>(off + 4)],
                             st.xs[static_cast<size_t>(off + 6)],
                             st.xs[static_cast<size_t>(off + 7)]);
            }
        }
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
            const int bo = ibr.state_offset;
            const int bb = ibr.bus_idx;
            const TerminalPhasor v{st.ys[static_cast<size_t>(2 * bb)],
                                   st.ys[static_cast<size_t>(2 * bb + 1)]};
            DeviceRuntimeView rt{st.ibr_online[static_cast<size_t>(q)], st.ibr_mode[static_cast<size_t>(q)],
                                 &st.u_live[static_cast<size_t>(3 * q)], 3, {}, 0.0};
            CurrentPhasor ic{};
            const int rc = ibr.device->eval_network_current(&st.xs[static_cast<size_t>(bo)], v, rt, ic);
            const std::complex<double> pwr =
                std::complex<double>(v.vr, v.vi) * std::conj(std::complex<double>(ic.ir, ic.ii)) * alloc.system_base_mva;
            const int angle_slot = (st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFL) ? 3 : 9;
            std::fprintf(traj_fp_, ",%.17g,%.17g,%.17g,%.17g,%d",
                         rc == OK ? pwr.real() : std::nan(""),
                         rc == OK ? pwr.imag() : std::nan(""),
                         st.u_live[static_cast<size_t>(3 * q)],
                         st.xs[static_cast<size_t>(bo + angle_slot)] +
                             static_cast<double>(st.ibr_turn[static_cast<size_t>(q)]) * kTwoPi,
                         st.ibr_online[static_cast<size_t>(q)]);
        }
    }
    std::fprintf(traj_fp_, "\n");

    if (mode_fp_) {
        std::fprintf(mode_fp_, "%.17g,%lld", st.t_s, step_idx);
        for (int q = 0; q < alloc.n_ibr; ++q) {
            std::fprintf(mode_fp_, ",%s", mode_int_label(st.ibr_mode[static_cast<size_t>(q)]));
        }
        std::fprintf(mode_fp_, "\n");
    }

    if (sev_fp_ && step_idx > 0) {
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const auto& r = st.freq_obs.sev_records[static_cast<size_t>(q)];
            if (r.S < 0.0) continue;
            std::fprintf(sev_fp_, "%.17g,%d,%d,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g\n",
                         st.t_s, q, static_cast<int>(st.ibr_mode[static_cast<size_t>(q)]),
                         r.S, r.Jv, r.Jf, r.Jrocof, r.Jrocov, r.f_local);
        }
    }
}

bool TelemetryWriter::finalize_outputs(const StudyConfig& cfg,
                                       const dev::DeviceRuntimeAllocation& alloc,
                                       const EngineMutableState& st,
                                       bool converged,
                                       std::string& err_out) {
    close_files();
    if (out_dir_.empty()) return true;

    // Write mode_events.json
    const std::string mpath = (std::filesystem::path(out_dir_) / "mode_events.json").string();
    std::FILE* mf = std::fopen(mpath.c_str(), "wb");
    if (!mf) {
        err_out = "Unable to write mode_events.json";
        return false;
    }
    std::fprintf(mf, "{\n");
    std::fprintf(mf, "  \"format\": \"mode-events-v1\",\n");
    std::fprintf(mf, "  \"method\": \"%s\",\n", json_esc(cfg.method.name).c_str());
    std::fprintf(mf, "  \"integrator\": \"%s\",\n", ts_integrator_name(cfg.solver.integrator));
    std::fprintf(mf, "  \"pf_method\": \"%s\",\n", pf_method_name(cfg.pf.method));
    std::fprintf(mf, "  \"converged\": %s,\n", converged ? "true" : "false");
    std::fprintf(mf, "  \"reference_owner\": %d,\n", st.ibr_ref_owner);
    std::fprintf(mf, "  \"n_events\": %zu,\n", st.mode_events.size());
    std::fprintf(mf, "  \"events\": [\n");
    for (size_t i = 0; i < st.mode_events.size(); ++i) {
        const auto& e = st.mode_events[i];
        std::fprintf(mf,
            "    {\"t\": %.17g, \"device\": %d, \"from\": %d, \"to\": %d, \"committed\": %d, "
            "\"policy\": \"%s\", \"evidence\": \"%s\", \"reason\": \"%s\", "
            "\"severity\": {\"S_i\": %.17g, \"Jv\": %.17g, \"Jf\": %.17g, \"Jrocof\": %.17g, \"Jrocov\": %.17g, \"f_coi\": %.17g, \"f_local\": %.17g}, "
            "\"reference_owner\": %d, \"continuity\": {\"jump\": %.17g, \"tol\": %.17g}, "
            "\"port\": {\"P_left\": %.17g, \"Q_left\": %.17g, \"P_right\": %.17g, \"Q_right\": %.17g, "
            "\"Vdc_left\": %.17g, \"Vdc_right\": %.17g, \"Idc_left\": %.17g, \"Idc_right\": %.17g}, "
            "\"kcl_max_g\": %.17g}%s\n",
            e.t_s, e.device_index, static_cast<int>(e.from_mode), static_cast<int>(e.to_mode),
            e.committed, json_esc(e.policy).c_str(), json_esc(e.evidence).c_str(), json_esc(e.reason).c_str(),
            e.S_i, e.Jv, e.Jf, e.Jrocof, e.Jrocov, e.f_coi, e.f_local,
            e.ref_owner, e.jump, e.tol,
            e.P_left, e.Q_left, e.P_right, e.Q_right,
            e.Vdc_left, e.Vdc_right, e.Idc_left, e.Idc_right,
            e.kcl_max_g,
            (i + 1 < st.mode_events.size()) ? "," : "");
    }
    std::fprintf(mf, "  ]\n}\n");
    std::fclose(mf);

    // Write converter_rating.json
    const std::string cpath = (std::filesystem::path(out_dir_) / "converter_rating.json").string();
    if (std::FILE* cf = std::fopen(cpath.c_str(), "wb")) {
        std::fprintf(cf, "{\"system_base_MVA\": %.17g, \"converters\": [", alloc.system_base_mva);
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
            std::fprintf(cf, "%s{\"id\": \"%s\", \"bus\": %d, \"rating_MVA\": %.17g, \"P0_pu\": %.17g, \"Q0_pu\": %.17g, \"kappa\": %.17g}",
                         q ? ", " : "", ibr.spec.id.c_str(), ibr.spec.bus_ext, ibr.resolved_rating_mva,
                         ibr.p0_sys_pu, ibr.q0_sys_pu, ibr.resolved_params.kappa);
        }
        std::fprintf(cf, "]}\n");
        std::fclose(cf);
    }

    // Write solver_failure.json if solver stopped early (never padded)
    if (st.failure.occurred) {
        const std::string spath = (std::filesystem::path(out_dir_) / "solver_failure.json").string();
        if (std::FILE* sf = std::fopen(spath.c_str(), "wb")) {
            std::fprintf(sf,
                "{\"stop_on_failure\":true,\"first_failed_t_s\":%.17g,"
                "\"last_accepted_t_s\":%.17g,\"requested_t_end_s\":%.17g,"
                "\"steps_attempted\":%lld,\"steps_accepted\":%lld,\"steps_failed\":%lld}\n",
                st.failure.first_failed_t_s, st.failure.last_accepted_t_s,
                st.failure.requested_t_end_s, st.failure.steps_attempted,
                st.failure.steps_accepted, st.failure.steps_failed);
            std::fclose(sf);
        }
    }
    return true;
}

} // namespace gfl::engine
