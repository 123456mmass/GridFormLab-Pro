#include "analysis/gfm_gfl_ratio.h"
#include "devices/device_registry.h"
#include "engine/simulation_session.h"
#include "engine/study_loader.h"
#include "methods/method_registry.h"
#include "network/case_loader.h"
#include "network/json_reader.h"
#include "network/power_flow.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

static void print_usage() {
    std::printf(
        "GridFormLab-Hybrid CLI\n"
        "Usage:\n"
        "  gfl_cli pf <network.json> [--method nr|damped_nr|gs|fdlf_xb|fdlf_bx|dcpf] [--kz <scale>]\n"
        "  gfl_cli run <case_dir> <study.json> <out_dir> [--pf <m>] [--integrator <i>] [--method <name>] [--t-end <s>] [--dt <s>]\n"
        "  gfl_cli gfm-ratio <case_dir> <study.json> <out_dir> [--critical-scr]\n"
        "  gfl_cli list-solvers\n"
        "  gfl_cli list-methods\n");
}

static std::string lower_copy(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

static bool resolve_case_paths(const std::string& case_arg,
                               std::string& net_path,
                               std::string& dev_path) {
    namespace fs = std::filesystem;
    const fs::path p(case_arg);
    net_path = (p / "network.json").string();
    dev_path = (p / "devices.json").string();
    return fs::exists(net_path) && fs::exists(dev_path);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }
    const std::string cmd = argv[1];
    if (cmd == "list-solvers") {
        std::printf("PowerFlow: newton_raphson, damped_newton, gauss_seidel, fast_decoupled_xb, fast_decoupled_bx, dc_power_flow\n");
        std::printf("TimeDomain: trapezoidal, trbdf2, backward_euler, bdf2, implicit_midpoint, adaptive_trapezoidal\n");
        return 0;
    }
    if (cmd == "list-methods") {
        const auto ms = gfl::methods::list_registered_methods();
        std::printf("Methods:");
        for (size_t i = 0; i < ms.size(); ++i) {
            std::printf("%s %s", i ? "," : "", ms[i].c_str());
        }
        std::printf("\n");
        return 0;
    }
    if (cmd == "pf") {
        if (argc < 3) {
            print_usage();
            return 1;
        }
        const std::string net_path = argv[2];
        gfl::PfConfig cfg;
        double k_z = 1.0;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--method") == 0 && i + 1 < argc) {
                if (!gfl::parse_pf_method(lower_copy(argv[++i]), cfg.method)) {
                    std::fprintf(stderr, "Unknown PF method: %s\n", argv[i]);
                    return 2;
                }
            } else if (std::strcmp(argv[i], "--kz") == 0 && i + 1 < argc) {
                k_z = std::atof(argv[++i]);
            }
        }
        gfl::net::NetworkModel net;
        std::string err;
        if (!gfl::net::load_network_from_json_file(net_path, net, err)) {
            std::fprintf(stderr, "Load error: %s\n", err.c_str());
            return 2;
        }
        if (k_z != 1.0) net.scale_series_impedance(k_z);
        gfl::net::PfResult res;
        const int rc = gfl::net::solve_power_flow(net, cfg, res);
        std::printf("{\"method\":\"%s\",\"converged\":%s,\"iterations\":%d,"
                    "\"mismatch_l2\":%.17g,\"mismatch_inf\":%.17g,"
                    "\"linear_approx\":%s}\n",
                    gfl::pf_method_name(res.method),
                    res.converged ? "true" : "false",
                    res.iterations, res.final_mismatch_l2, res.final_mismatch_inf,
                    res.is_linear_approx ? "true" : "false");
        return (rc == gfl::OK) ? 0 : 3;
    }
    if (cmd == "run" || cmd == "gfm-ratio") {
        if (argc < 5) {
            print_usage();
            return 1;
        }
        std::string net_path, dev_path;
        if (!resolve_case_paths(argv[2], net_path, dev_path)) {
            std::fprintf(stderr, "Case dir missing network.json or devices.json: %s\n", argv[2]);
            return 2;
        }
        const std::string study_path = argv[3];
        const std::string out_dir = argv[4];

        gfl::net::NetworkModel net;
        gfl::dev::CaseDevices devs;
        gfl::StudyConfig cfg;
        std::string err;
        if (!gfl::net::load_network_from_json_file(net_path, net, err) ||
            !gfl::dev::load_devices_from_json_file(dev_path, devs, err) ||
            !gfl::engine::load_study_config_from_json_file(study_path, cfg, err)) {
            std::fprintf(stderr, "Load error: %s\n", err.c_str());
            return 2;
        }
        for (int i = 5; i < argc; ++i) {
            if (std::strcmp(argv[i], "--pf") == 0 && i + 1 < argc) {
                if (!gfl::parse_pf_method(lower_copy(argv[++i]), cfg.pf.method)) {
                    std::fprintf(stderr, "Unknown PF method: %s\n", argv[i]);
                    return 2;
                }
            } else if (std::strcmp(argv[i], "--integrator") == 0 && i + 1 < argc) {
                if (!gfl::parse_ts_integrator(lower_copy(argv[++i]), cfg.solver.integrator)) {
                    std::fprintf(stderr, "Unknown TS integrator: %s\n", argv[i]);
                    return 2;
                }
            } else if (std::strcmp(argv[i], "--method") == 0 && i + 1 < argc) {
                cfg.method.name = lower_copy(argv[++i]);
            } else if (std::strcmp(argv[i], "--t-end") == 0 && i + 1 < argc) {
                cfg.solver.t_end_s = std::atof(argv[++i]);
            } else if (std::strcmp(argv[i], "--dt") == 0 && i + 1 < argc) {
                cfg.solver.dt_s = std::atof(argv[++i]);
            } else if (std::strcmp(argv[i], "--critical-scr") == 0) {
                cfg.ratio_study.find_critical_scr = true;
            }
        }
        if (!out_dir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(out_dir, ec);
        }

        if (cmd == "gfm-ratio") {
            gfl::analysis::RatioStudyReport rep;
            if (!gfl::analysis::run_gfm_gfl_ratio_study(net, devs, cfg, out_dir, rep, err)) {
                std::fprintf(stderr, "Ratio study failed: %s\n", err.c_str());
                return 3;
            }
            std::printf("{\"points\":%zu,\"critical_scr\":%zu,\"out_dir\":\"%s\"}\n",
                        rep.points.size(), rep.critical_scr.size(),
                        gfl::net::json_escape(out_dir).c_str());
            return 0;
        }

        gfl::engine::SimulationSession sess;
        auto method = gfl::methods::create_method(cfg.method, &sess);
        if (!sess.init(net, devs, cfg, method.get(), out_dir, &err)) {
            std::fprintf(stderr, "Init failed: %s\n", err.c_str());
            return 3;
        }
        const gfl::Status rc = sess.run_to(cfg.solver.t_end_s);
        sess.finalize(&err);
        const auto& st = sess.state();
        std::printf("{\"converged\":%s,\"halted\":%s,\"t_s\":%.9f,"
                    "\"steps_accepted\":%lld,\"mode_events\":%zu}\n",
                    sess.converged() ? "true" : "false",
                    sess.halted() ? "true" : "false",
                    st.t_s, st.steps_accepted, st.mode_events.size());
        return (rc == gfl::OK) ? 0 : 4;
    }
    print_usage();
    return 1;
}
