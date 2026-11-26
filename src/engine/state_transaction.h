#ifndef GFL_HYBRID_ENGINE_STATE_TRANSACTION_H
#define GFL_HYBRID_ENGINE_STATE_TRANSACTION_H

#include "gfl_hybrid/config.h"
#include "observers/freq_estimator.h"
#include "observers/protection_relays.h"

#include <complex>
#include <string>
#include <vector>

namespace gfl::engine {

struct ModeEventRecord {
    double t_s = 0.0;
    int device_index = -1;
    IbrMode from_mode = IbrMode::GFL;
    IbrMode to_mode = IbrMode::GFM;
    int committed = 0;
    std::string policy;
    std::string evidence;
    std::string reason;
    double S_i = -1.0, Jv = -1.0, Jf = -1.0, Jrocof = -1.0, Jrocov = -1.0;
    double f_coi = -1.0, f_local = -1.0;
    int ref_owner = -1;
    double jump = -1.0, tol = 1e-10, kcl_max_g = -1.0;
    double P_left = 0.0, Q_left = 0.0, P_right = 0.0, Q_right = 0.0;
    double Vdc_left = 0.0, Vdc_right = 0.0, Idc_left = 0.0, Idc_right = 0.0;
    double q_t = -1.0, q_f = 60.0, q_rocof = 0.0, q_vmin = 2.0;
    int q_valid = 0, q_fail = 0;
};

struct RuntimeEventRecord {
    double t_s = 0.0;
    std::string kind;
    double detail_a = 0.0;
    double detail_b = 0.0;
    std::string note;
};

struct SolverFailureRecord {
    bool occurred = false;
    double first_failed_t_s = 0.0;
    double last_accepted_t_s = 0.0;
    double requested_t_end_s = 0.0;
    long long steps_attempted = 0;
    long long steps_accepted = 0;
    long long steps_failed = 0;
};

struct EngineMutableState {
    double t_s = 0.0;
    long long step_count = 0;
    long long steps_attempted = 0;
    long long steps_accepted = 0;
    long long steps_failed = 0;
    long long jacobian_evaluations = 0;
    long long newton_iters_total = 0;

    std::vector<double> xs;               // nx_dyn
    std::vector<double> ys;               // 2 * n_bus
    std::vector<double> f0;               // nx_dyn
    std::vector<double> u_live;           // 3 * n_ibr
    std::vector<double> u_sg;             // 2 * n_sg (or 3 * n_sg)
    std::vector<double> sg_external_trim; // n_sg
    std::vector<double> sg_base_ref;      // n_sg (terminal PF P0)

    std::vector<int> sg_online;
    std::vector<int> ibr_online;
    std::vector<IbrMode> ibr_mode;
    std::vector<IbrDualRegime> ibr_frz;

    int ibr_ref_owner = -1;
    std::vector<int> ref_follower;
    bool ref_constraint_on = false;
    bool ref_constraint_used = false;
    std::vector<double> ibr_a0; // warm-point bus phase angles per IBR

    double gfm_aw_gain = 0.0;
    bool gfm_aw_active = false;

    std::vector<std::complex<double>> Ynet;
    std::vector<std::complex<double>> Ytopo;
    std::vector<std::complex<double>> Ycur;
    std::vector<char> br_open;
    std::vector<double> ld_scale;
    int n_branch_open = 0;
    long ycur_epoch = 0;
    bool fault_zf_valid = false;
    int fault_bus_idx = -1;
    std::complex<double> fault_zf{0.0, 0.0};

    bool f0_dirty = false;
    size_t next_event_idx = 0;
    long long n_events_applied = 0;

    obs::FreqEstimator freq_obs;
    obs::ProtectionState prot_state;

    std::vector<long> sg_turn;
    std::vector<long> sg_pll_turn;
    std::vector<long> ibr_turn;

    // Multi-step BDF2 state (automatically reset on discontinuity)
    std::vector<double> bdf2_x_prev;
    double bdf2_h_prev = 0.0;
    bool bdf2_has_prev = false;

    // AdaptiveTrapezoidal current step size
    double adaptive_dt_s = 0.001;

    std::vector<ModeEventRecord> mode_events;
    std::vector<RuntimeEventRecord> runtime_events;
    SolverFailureRecord failure;
};

// Atomic snapshot/rollback helper around EngineMutableState for fail-closed boundary transitions.
class StateTransaction {
public:
    explicit StateTransaction(EngineMutableState& target)
        : target_(target), saved_(target) {}

    void commit() { committed_ = true; }
    void rollback() {
        target_ = saved_;
        committed_ = true;
    }

    ~StateTransaction() {
        if (!committed_) {
            target_ = saved_;
        }
    }

private:
    EngineMutableState& target_;
    EngineMutableState saved_;
    bool committed_ = false;
};

} // namespace gfl::engine

#endif // GFL_HYBRID_ENGINE_STATE_TRANSACTION_H
