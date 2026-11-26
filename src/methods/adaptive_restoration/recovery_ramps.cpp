#include "methods/adaptive_restoration/recovery_ramps.h"

#include <cmath>
#include <cstdio>

namespace gfl::methods::adaptive {

namespace {

inline double ramp_step(double val, double target, double h, double remaining) {
    if (!(remaining > h)) return target;
    return val + (target - val) * (h / remaining);
}

} // namespace

void RecoveryRampsCoordinator::init(int /*n_sg*/, int /*n_ibr*/) {
    q_elapsed_ = 0.0;
    sg_elapsed_ = 0.0;
    q_start_t_ = -1.0;
    q_done_t_ = -1.0;
    sg_start_t_ = -1.0;
    sg_done_t_ = -1.0;
    q_done_ = false;
    sg_done_ = false;
}

void RecoveryRampsCoordinator::step(engine::SimulationSession& session,
                                    const MethodConfig& mcfg,
                                    double h_s,
                                    bool fleet_back,
                                    bool rd_full) {
    if (!mcfg.recovery.enabled) return;
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    const double t = st.t_s;

    if (!fleet_back) {
        q_elapsed_ = 0.0;
        q_done_ = false;
    } else if (!q_done_) {
        if (q_elapsed_ == 0.0) q_start_t_ = t;
        const double remaining = mcfg.recovery.q_return_s - q_elapsed_;
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const size_t qi = static_cast<size_t>(q);
            const double cur_q = st.u_live[3 * qi + 1];
            const double target_q = alloc.ibrs[qi].u0[1];
            const double next_q = ramp_step(cur_q, target_q, h_s, remaining);
            session.set_ibr_ref(q, st.u_live[3 * qi + 0], next_q, 0.0);
        }
        q_elapsed_ += h_s;
        if (!(remaining > h_s)) {
            q_done_ = true;
            q_done_t_ = t;
        }
    }

    if (!rd_full) {
        sg_elapsed_ = 0.0;
        sg_done_ = false;
    } else if (!sg_done_) {
        if (sg_elapsed_ == 0.0) sg_start_t_ = t;
        const double remaining = mcfg.recovery.sg_return_s - sg_elapsed_;
        for (int k = 0; k < alloc.n_sg; ++k) {
            const size_t ki = static_cast<size_t>(k);
            if (alloc.sgs[ki].spec.model != SgModelType::Kundur6) continue;
            const double cur_p = st.u_sg[2 * ki];
            const double target_p = alloc.sgs[ki].u0[0];
            const double next_p = ramp_step(cur_p, target_p, h_s, remaining);
            session.set_sg_ref_and_trim(k, next_p, st.sg_external_trim[ki]);
        }
        sg_elapsed_ += h_s;
        if (!(remaining > h_s)) {
            sg_done_ = true;
            sg_done_t_ = t;
        }
    }
}

bool RecoveryRampsCoordinator::write_recovery_json(const std::string& out_dir,
                                                   const engine::SimulationSession& session) const {
    if (out_dir.empty()) return true;
    const std::string path = out_dir + "/kundur6_recovery.json";
    std::FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return false;
    const auto& st = session.state();
    const auto& cfg = session.config().method.recovery;
    std::fprintf(fp,
        "{\n"
        "  \"q_return_s\": %.9f,\n"
        "  \"sg_return_s\": %.9f,\n"
        "  \"q_start_t\": %.9f,\n"
        "  \"q_done_t\": %.9f,\n"
        "  \"q_done\": %s,\n"
        "  \"sg_start_t\": %.9f,\n"
        "  \"sg_done_t\": %.9f,\n"
        "  \"sg_done\": %s,\n"
        "  \"final_t_s\": %.9f\n"
        "}\n",
        cfg.q_return_s, cfg.sg_return_s,
        q_start_t_, q_done_t_, q_done_ ? "true" : "false",
        sg_start_t_, sg_done_t_, sg_done_ ? "true" : "false",
        st.t_s);
    std::fclose(fp);
    return true;
}

} // namespace gfl::methods::adaptive
