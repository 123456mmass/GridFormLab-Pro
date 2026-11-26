#ifndef GFL_HYBRID_DEVICES_SG_KUNDUR6_GOV_H
#define GFL_HYBRID_DEVICES_SG_KUNDUR6_GOV_H

#include "gfl_hybrid/device_interface.h"
#include "devices/sg_kundur6_machine.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace gfl::dev {

constexpr int SG_KUNDUR6_PLANT_NX = 11;
constexpr uint32_t SG_TRIM_NONE = 0u;
constexpr uint32_t SG_TRIM_EMBEDDED = 1u;
constexpr uint32_t SG_TRIM_EXTERNAL = 2u;

struct SgKundur6ControlParams {
    double no_load_loss_pu = 0.0;
    double Pmax_pu = 1.1;
    double Tsv_s = 0.2;
    double Tch_s = 0.5;
    double Komega = 0.05;
    double Ktheta = 0.05;
    double K_online_droop = 20.0;
    double pll_Kp_rad_s = 20.0;
    double pll_Ki_rad_s2 = 200.0;
    double pll_phase_limit_rad = 1.0471975511965976;
    double pll_frequency_limit_pu = 0.1;
    double omega_min_pu = 0.2;
    uint32_t trim_owner = SG_TRIM_EXTERNAL;
    uint32_t reserved = 0;
    double agc_Ki = 0.0;
    double agc_max_trim = 0.0;
};

struct SgKundur6PlantParams {
    SgKundur6MachineParams machine;
    SgKundur6ControlParams control;
    double system_base_MVA = 100.0;
    double system_voltage_base_kV = 230.0;
};

struct SgKundur6Inputs {
    double P_ref_system_pu = 0.0;
    double Efd = 1.0;
    double external_trim_system_pu = 0.0;
};

struct SgKundur6PlantObs {
    SgKundur6MachineObs machine;
    double Pt_system_pu = 0.0;
    double Qt_system_pu = 0.0;
    double Pm_system_pu = 0.0;
    double Ir_system_pu = 0.0;
    double Ii_system_pu = 0.0;
    double governor_headroom_system_pu = 0.0;
    double Vmachine_r_system_pu = 0.0;
    double Vmachine_i_system_pu = 0.0;
    double frequency_machine_Hz = 60.0;
    int frequency_machine_valid = 0;
};

struct SgKundur6SyncLimits {
    double voltage_system_pu = 0.05;
    double angle_rad = 0.17453292519943295;
    double frequency_Hz = 0.5;
};

struct SgKundur6SyncResult {
    double delta_voltage_system_pu = 0.0;
    double delta_angle_rad = 0.0;
    double delta_frequency_Hz = 0.0;
    int measurement_valid = 0;
    int permitted = 0;
};

int sg_kundur6_plant_validate(const SgKundur6PlantParams& p);
int sg_kundur6_plant_f(const double x[11], double Vr, double Vi,
                       const SgKundur6Inputs& u, int online,
                       const SgKundur6PlantParams& p, double dx[11]);
int sg_kundur6_plant_current(const double x[11], double Vr, double Vi, int online,
                             const SgKundur6PlantParams& p, double& Ir, double& Ii);
int sg_kundur6_plant_observe(const double x[11], double Vr, double Vi,
                             const SgKundur6Inputs& u, int online,
                             const SgKundur6PlantParams& p, SgKundur6PlantObs& o);
int sg_kundur6_plant_equilibrium(double Vr, double Vi, double P, double Q,
                                 const SgKundur6PlantParams& p,
                                 double x[11], SgKundur6Inputs& u0);
int sg_kundur6_plant_sync(const SgKundur6PlantObs& machine,
                          double Vr, double Vi, double bus_frequency_Hz,
                          int bus_frequency_valid, const SgKundur6SyncLimits& limits,
                          SgKundur6SyncResult& result);

inline double wrap_angle_pi(double a) {
    double r = std::fmod(a + 3.14159265358979323846, 6.28318530717958647693);
    if (r < 0.0) r += 6.28318530717958647693;
    return r - 3.14159265358979323846;
}

class SgKundur6Device : public IDevice {
public:
    SgKundur6Device(std::string id, int bus_ext, int bus_idx, SgKundur6PlantParams params);

    const std::string& id() const override { return id_; }
    const std::string& kind() const override { return kind_; }
    int bus_ext() const override { return bus_ext_; }
    int bus_idx() const override { return bus_idx_; }
    int num_states() const override { return SG_KUNDUR6_PLANT_NX; }
    bool is_voltage_forming(IbrMode /*mode*/, int online) const override { return online != 0; }

    Status init_equilibrium(TerminalPhasor v0, double p_sys_pu, double q_sys_pu,
                            IbrMode /*initial_mode*/, double* x_out, double* u_out) const override;

    Status eval_rhs(const double* x, TerminalPhasor v, const DeviceRuntimeView& rt,
                    bool /*freeze_limiters*/, double* dx_out) const override;

    Status eval_network_current(const double* x, TerminalPhasor v,
                                const DeviceRuntimeView& rt,
                                CurrentPhasor& i_out) const override;

    Status update_limiter_regime(const double* /*x*/, TerminalPhasor /*v*/,
                                 const double* /*u_ref*/, IbrMode /*mode*/, int /*online*/,
                                 IbrDualRegime& regime_out) const override {
        regime_out = IbrDualRegime{};
        return OK;
    }

    const SgKundur6PlantParams& params() const { return params_; }
    double system_scale() const { return params_.machine.Mbase_MVA / params_.system_base_MVA; }
    double inertia_sys() const { return params_.machine.H * system_scale(); }
    double pmax_sys() const { return params_.control.Pmax_pu * system_scale(); }
    double loss0_sys() const { return params_.control.no_load_loss_pu * system_scale(); }
    double droop_sys() const { return params_.control.K_online_droop * system_scale(); }

    double reference_cap(const double* x, double external_trim, double margin) const;
    bool trim_bounds(const double* x, double pref_sys, double margin, double& lo, double& hi) const;
    bool reference_affine(const double* x, double vr, double vi, double external_trim,
                          double& gain, double& offset) const;
    bool current_jacobian(const double* x, int online, double jac_row_major[4]) const;

private:
    std::string id_;
    std::string kind_ = "sg_kundur6";
    int bus_ext_ = 0;
    int bus_idx_ = -1;
    SgKundur6PlantParams params_;
};

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_SG_KUNDUR6_GOV_H
