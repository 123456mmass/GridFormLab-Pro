#ifndef GFL_HYBRID_ENGINE_SIMULATION_SESSION_H
#define GFL_HYBRID_ENGINE_SIMULATION_SESSION_H

#include "gfl_hybrid/config.h"
#include "gfl_hybrid/method_interface.h"
#include "devices/device_registry.h"
#include "engine/dae_integrator.h"
#include "engine/jacobian_workspace.h"
#include "engine/state_transaction.h"
#include "engine/telemetry_writer.h"
#include "network/network_model.h"
#include "network/power_flow.h"
#include "observers/scr_screener.h"
#include "observers/sssa_analyzer.h"

#include <memory>
#include <string>
#include <vector>

namespace gfl::engine {

class SimulationSession {
public:
    SimulationSession() = default;

    // Initialize session from declarative NetworkModel, CaseDevices, StudyConfig, and optional IMethod.
    bool init(const net::NetworkModel& net,
              const dev::CaseDevices& case_devices,
              const StudyConfig& study_cfg,
              IMethod* method = nullptr,
              const std::string& out_dir = "",
              std::string* err_out = nullptr);

    // Attach or swap active control method (non-owning).
    void set_method(IMethod* method) { method_ = method; }

    // Apply a scheduled or ad-hoc grid event (or simultaneous batch) atomically (rollback if KCL/RHS fails).
    Status apply_event(const ScheduledEvent& ev, std::string* reason_out = nullptr);
    Status apply_event_batch(const std::vector<ScheduledEvent>& batch, std::string* reason_out = nullptr);

    // Switch an IBR unit cleanly between GFL and GFM with continuity & KCL checks.
    Status try_switch_ibr_mode(int ibr_idx,
                               IbrMode target_mode,
                               double tol = 1e-10,
                               const std::string& evidence = "manual_switch",
                               bool check_kcl = true,
                               ModeEventRecord* rec_out = nullptr);

    // Close or reopen a synchronous generator breaker atomically (with KCL & domain verification).
    Status try_close_sg_breaker(int sg_idx,
                                double p_ref_frac = 1.0,
                                const std::string& reason = "sg_close");
    Status reopen_sg_breaker(int sg_idx,
                             const std::string& reason = "p0_reject");

    // Direct reference adjustment helpers (used by Step-API / Python controllers).
    Status set_ibr_ref(int ibr_idx, double p_ref_pu, double q_ref_pu, double dw_ref_pu = 0.0);
    Status set_sg_ref_and_trim(int sg_idx, double p_ref_sys_pu, double external_trim_sys_pu);
    void set_gfm_aw_active(bool active);
    void set_ref_constraints(bool enable_coordinated);

    // Advance one DAE step (or adaptive substep bounded to next event).
    Status step(double dt_override_s = 0.0);

    // Run until t_end_s (or stop_on_failure).
    Status run_to(double t_end_s);

    // Finalize and flush telemetry artifacts to out_dir.
    bool finalize(std::string* err_out = nullptr);

    // Read-only views for controllers, Python FFI, and analysis tools.
    SystemSnapshotView snapshot_view() const;
    const dev::DeviceRuntimeAllocation& allocation() const { return alloc_; }
    const EngineMutableState& state() const { return st_; }
    const net::PfResult& pf_result() const { return pf_res_; }
    const net::NetworkModel& network() const { return net_; }
    const StudyConfig& config() const { return cfg_; }
    const obs::ScrScreener& scr_screener() const { return scr_screener_; }
    const TrajectoryBuffer& trajectory() const { return telemetry_.buffer(); }
    bool has_kundur6() const { return has_kundur6_; }
    bool halted() const { return halted_; }
    bool converged() const { return converged_; }
    const std::string& last_error() const { return last_error_; }

    // Evaluate SSSA damping on current state + candidate GFM configuration set.
    obs::SssaResult evaluate_candidate_sssa(const std::vector<int>& gfm_set,
                                            bool solve_equil,
                                            bool continuation,
                                            double zeta_min_target);

    // Export full Schur-reduced state matrix A_ss & state labels for modal/participation analysis.
    obs::StateMatrixExport export_candidate_state_matrix(const std::vector<int>& gfm_set,
                                                         bool solve_equil,
                                                         bool continuation);

    // Utility accessors for restoration sub-controllers
    const std::string& out_dir() const { return out_dir_; }
    void refresh_scr();
    void refresh_quality_and_severity();
    void schedule_runtime_event(const ScheduledEvent& ev);
    double v0_mag(int bus_idx) const { return v0_mag_[static_cast<size_t>(bus_idx)]; }
    void stamp_quality_on_mode_event(ModeEventRecord& rec) const;
    void append_mode_event(const ModeEventRecord& rec) { st_.mode_events.push_back(rec); }
    obs::ProtectionState& mutable_protection() { return st_.prot_state; }
    obs::FreqEstimator& mutable_freq_obs() { return st_.freq_obs; }
    EngineMutableState& mutable_state() { return st_; }

private:
    bool execute_action_queue(const ControlActionQueue& actions);
    void update_coordinated_ref_constraints();

    net::NetworkModel net_;
    dev::CaseDevices case_devs_;
    StudyConfig cfg_;
    std::string out_dir_;
    net::PfResult pf_res_;
    dev::DeviceRuntimeAllocation alloc_;
    std::vector<std::complex<double>> v0_complex_;
    std::vector<double> v0_mag_;
    std::vector<ScheduledEvent> sorted_events_;

    EngineMutableState st_;
    JacobianWorkspace jws_;
    DaeIntegrator integrator_;
    obs::ScrScreener scr_screener_;
    TelemetryWriter telemetry_;
    IMethod* method_ = nullptr;

    bool has_kundur6_ = false;
    bool initialized_ = false;
    bool finalized_ = false;
    bool halted_ = false;
    bool converged_ = true;
    std::string last_error_;
};

} // namespace gfl::engine

#endif // GFL_HYBRID_ENGINE_SIMULATION_SESSION_H
