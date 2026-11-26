#ifndef GFL_HYBRID_METHOD_INTERFACE_H
#define GFL_HYBRID_METHOD_INTERFACE_H

#include "gfl_hybrid/types.h"

#include <string>
#include <vector>

namespace gfl {

struct IbrSnapshotInfo {
    int index = 0;
    std::string id;
    int bus_ext = 0;
    int bus_idx = 0;
    IbrMode mode = IbrMode::GFL;
    int online = 1;
    double rating_mva = 100.0;
    double kappa = 1.0;
    double v_mag_pu = 1.0;
    double f_local_hz = 60.0;
    double p_sys_pu = 0.0;
    double q_sys_pu = 0.0;
    double p_ref_pu = 0.0;
    double q_ref_pu = 0.0;
    double scr_local = 0.0;
    double severity_index = 0.0;
};

struct SgSnapshotInfo {
    int index = 0;
    std::string id;
    int bus_ext = 0;
    int bus_idx = 0;
    int online = 1;
    double delta_rad = 0.0;
    double omega_pu = 1.0;
    double p_sys_pu = 0.0;
    double q_sys_pu = 0.0;
    double p_ref_pu = 0.0;
    double external_trim_pu = 0.0;
};

struct SystemSnapshotView {
    double t_s = 0.0;
    double dt_s = 0.0;
    int gra = 1; // 1 if >= 1 SG is online, 0 if none
    int ref_owner_ibr = -1;
    double f_sys_hz = 60.0;
    double rocof_hz_s = 0.0;
    double v_min_pu = 1.0;
    double v_max_pu = 1.0;
    bool qstop_passing = true;
    int qstop_fail_mask = 0;
    std::vector<double> bus_v_mag;
    std::vector<double> bus_v_ang_rad;
    std::vector<SgSnapshotInfo> sgs;
    std::vector<IbrSnapshotInfo> ibrs;
};

struct ModeTransferRequest {
    int ibr_index = -1;
    IbrMode target_mode = IbrMode::GFM;
    double tol = 1e-10;
    std::string evidence;
};

struct SgCloseRequest {
    int sg_index = -1;
    double p_ref_sys_pu = 0.0;
    std::string reason;
};

struct IbrRefUpdate {
    int ibr_index = -1;
    double p_ref_pu = 0.0;
    double q_ref_pu = 0.0;
    double dw_ref_pu = 0.0;
};

struct SgTrimUpdate {
    int sg_index = -1;
    double p_ref_sys_pu = 0.0;
    double external_trim_sys_pu = 0.0;
};

struct ControlActionQueue {
    std::vector<ModeTransferRequest> mode_transfers;
    std::vector<SgCloseRequest> sg_closes;
    std::vector<IbrRefUpdate> ibr_refs;
    std::vector<SgTrimUpdate> sg_trims;

    void clear() {
        mode_transfers.clear();
        sg_closes.clear();
        ibr_refs.clear();
        sg_trims.clear();
    }
};

class IMethod {
public:
    virtual ~IMethod() = default;
    virtual const std::string& name() const = 0;
    virtual bool manages_quality_refresh() const { return false; }
    virtual void on_init(const SystemSnapshotView& view) = 0;
    virtual void on_event(const ScheduledEvent& ev, const SystemSnapshotView& view) {}
    virtual void on_step_decision(const SystemSnapshotView& view, ControlActionQueue& actions) = 0;
    virtual void on_finish(const SystemSnapshotView& view) {}
};

} // namespace gfl

#endif // GFL_HYBRID_METHOD_INTERFACE_H
