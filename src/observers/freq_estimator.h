#ifndef GFL_HYBRID_OBSERVERS_FREQ_ESTIMATOR_H
#define GFL_HYBRID_OBSERVERS_FREQ_ESTIMATOR_H

#include "gfl_hybrid/config.h"
#include "devices/device_registry.h"

#include <deque>
#include <utility>
#include <vector>

namespace gfl::obs {

inline double qstop_system_rocof(bool have_history, double t_now, double t_then,
                                 double f_now, double f_then,
                                 double warm_since, double warm_s) {
    if (!have_history || !(t_now > t_then)) return 0.0;
    if (warm_since >= 0.0 && t_now - warm_since < warm_s) return 0.0;
    return std::fabs((f_now - f_then) / (t_now - t_then));
}

inline double qstop_restart_frequency(bool have_history, double last_measured,
                                      double f0_hz = 60.0) {
    return have_history ? last_measured : f0_hz;
}

// 100 ms unwrapped terminal-bus angle frequency meter per SG (matching BusFrequency).
struct SyncFrequencyMeter {
    std::deque<std::pair<double, double>> history;
    double angle = 0.0;
    double frequency = 0.0;
    double stamp = -1.0;
    bool valid = false;

    void reset();
    void sample(double t, double vr, double vi, double nominal_hz, bool discontinuity = false);
};

struct IbrSeverityRecord {
    double S = -1.0;
    double Jv = -1.0;
    double Jf = -1.0;
    double Jrocof = -1.0;
    double Jrocov = -1.0;
    double f_local = 60.0;
    double Jscr = -1.0;
};

struct FreqEstimator {
    int n_bus = 0;
    int n_sg = 0;
    int n_ibr = 0;
    double f0_hz = 60.0;

    // 100 ms per-bus angle histories & filtered system quality state
    std::vector<std::deque<std::pair<double, double>>> q_hist;
    std::vector<double> q_ang, q_f100, q_fprev, q_tprev, q_seg;
    std::deque<std::pair<double, double>> q_sys_hist;
    double q_sys_seg = -1.0;
    double q_f_sys = 60.0;
    double q_rocof = 0.0;
    double q_vmin = 2.0;
    double q_meas_t = -1.0;
    int q_fail = 0;
    int q_restart = 1;

    // QSTOP latches
    double q_ok_since = -1.0;
    double q_stop_t = -1.0;
    double q_stop_held = 0.0;
    double q_fail_since = -1.0;
    double q_rearm_t = -1.0;
    double q_rearm_f = 0.0;
    double q_rearm_v = 0.0;
    int q_rearm_n = 0;
    int q_rearm_why = 0;
    double q_stop_f = 0.0;
    double q_stop_r = 0.0;
    double q_stop_v = 0.0;
    std::vector<double> q_pass_t;
    int q_was_pass = 0;
    int q_stop_done = 0;
    int q_gra_prev = 1;

    // Causal per-IBR backward-difference rate stencil & severity state
    std::vector<double> sev_th, sev_f, sev_vm, sev_t_hist, sev_t_seg;
    std::vector<int> sev_restart;
    int sev_rate_dirty = 1;
    std::vector<IbrSeverityRecord> sev_records;
    double f_coi_hz = 60.0;

    // Per-SG bus frequency meters
    std::vector<SyncFrequencyMeter> sync_meters;

    void init(int nb, int nsg, int nibr, double f_nom_hz = 60.0);
    void reset_sync_meters();
    void mark_discontinuity(int specific_ibr = -1);

    static double compute_coi_hz(double f0,
                                 const dev::DeviceRuntimeAllocation& alloc,
                                 const std::vector<double>& xs,
                                 const std::vector<int>& sg_online,
                                 const std::vector<int>& ibr_online,
                                 const std::vector<IbrMode>& ibr_mode);

    // Update bus-angle quality + COI frequency + causal per-IBR severity rates.
    void update_quality_and_severity(double t,
                                     const QStopConfig& qcfg,
                                     const MethodConfig& mcfg,
                                     bool release_enabled,
                                     const dev::DeviceRuntimeAllocation& alloc,
                                     const std::vector<double>& xs,
                                     const std::vector<double>& ys,
                                     const std::vector<double>& v0_mag,
                                     const std::vector<int>& sg_online,
                                     const std::vector<int>& ibr_online,
                                     const std::vector<IbrMode>& ibr_mode,
                                     const std::vector<double>& j_scr_vec,
                                     bool scr_sufficient_now,
                                     int gra_now);

    void update_sync_meters(double t,
                            const dev::DeviceRuntimeAllocation& alloc,
                            const std::vector<double>& ys);
};

} // namespace gfl::obs

#endif // GFL_HYBRID_OBSERVERS_FREQ_ESTIMATOR_H
