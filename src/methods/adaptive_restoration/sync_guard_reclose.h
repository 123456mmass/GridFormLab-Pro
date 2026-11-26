#ifndef GFL_HYBRID_METHODS_ADAPTIVE_SYNC_GUARD_RECLOSE_H
#define GFL_HYBRID_METHODS_ADAPTIVE_SYNC_GUARD_RECLOSE_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <string>
#include <vector>

namespace gfl::methods::adaptive {

struct GuardAttemptLog {
    double t_s = 0.0;
    int sg_index = -1;
    bool permitted = false;
    double dv_pu = 0.0;
    double df_hz = 0.0;
    double dtheta_deg = 0.0;
    std::string status;
};

class SyncGuardReclose {
public:
    void init(int n_sg);
    void arm_sg_close(int sg_idx, double t_s);
    void on_sg_trip(int sg_idx);
    void on_load_restored() { load_restore_done_ = true; }

    // Evaluates guard gates + post-close P0 first-swing window and closes/reopens breakers atomically.
    void step(engine::SimulationSession& session,
              const MethodConfig& mcfg,
              double h_s,
              int& first_accept_sg_out,
              int& p0_rejected_sg_out);

    void maybe_open_calm_window(const engine::SimulationSession& session,
                                const MethodConfig& mcfg,
                                bool rd_busy,
                                const std::vector<double>& sev_dn_since);

    double last_reclose_t() const { return last_reclose_t_; }
    double t_close_edge() const { return t_close_edge_; }
    bool any_reclosed() const { return any_reclosed_; }
    bool load_restore_done() const { return load_restore_done_; }
    bool release_window() const { return release_window_; }
    void close_release_window() { release_window_ = false; }

    bool any_p0_pending(const engine::EngineMutableState& st) const;
    bool fleet_back(const engine::EngineMutableState& st) const;
    const std::vector<GuardAttemptLog>& logs() const { return logs_; }

    bool write_guard_json(const std::string& out_dir) const;

private:
    std::vector<bool> armed_;
    std::vector<double> armed_t_;
    std::vector<double> sync_ok_since_;
    std::vector<double> slip_ok_since_;

    std::vector<bool> fired_;
    std::vector<double> t_fire_;
    std::vector<bool> p0_accepted_;
    std::vector<int> p0_rejected_count_;
    std::vector<double> p0_neg_run_;
    std::vector<double> p0_pos_run_;
    std::vector<double> p0_pos_best_;
    std::vector<double> p0_min_pe_;

    std::vector<GuardAttemptLog> logs_;
    double last_reclose_t_ = -1e30;
    double t_close_edge_ = -1e30;
    double t_close_actual_ = -1e30;
    bool any_reclosed_ = false;
    bool sg_ever_off_ = false;
    bool release_window_ = false;
    bool load_restore_scheduled_ = false;
    bool load_restore_done_ = false;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_SYNC_GUARD_RECLOSE_H
