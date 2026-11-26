#ifndef GFL_HYBRID_DEVICES_IBR_DUAL_H
#define GFL_HYBRID_DEVICES_IBR_DUAL_H

#include "gfl_hybrid/device_interface.h"
#include "devices/dc_link.h"

#include <string>

namespace gfl::dev {

constexpr int kIbrDualNx = 17;

// Optional IEEE 2800 dynamic reactive-current Fault Ride-Through (LVRT) support
struct IbrLvrtParams {
    bool enabled = false;
    double v_on_pu = 0.85;
    double v_deadband_pu = 0.10;
    double k_qv = 2.0;
    bool q_priority = true;
};

// Superset state vector (17 doubles):
//   [0..2]  id, iq, Vdc                  (shared plant)
//   [3..8]  delta_PLL, xi_PLL, xi_P, xi_Q, xi_Id, xi_Iq   (GFL ctrl)
//   [9..15] delta_VSG, omega_VSG, E, xi_Vd, xi_Vq, xi_Id_gfm, xi_Iq_gfm (GFM ctrl)
//   [16]    Idc                          (shared plant)
struct IbrDualParams {
    // GFL / shared AC filter & DC reference
    double Lf = 0.15;
    double Rf = 0.015;
    double Cdc = 0.10;
    double Vdc_ref = 1.0;
    double Imax = 1.2;
    double kpPLL = 1.2;
    double kiPLL = 5.0;
    double kpP = 0.8;
    double kiP = 2.5;
    double kpQ = 0.8;
    double kiQ = 2.5;
    double kpI = 0.3;
    double kiI = 4.0;
    // GFM virtual synchronous generator & outer voltage loop
    double M = 2.4;
    double Dv = 20.0;
    double tauE = 0.05;
    double kQ = 0.25;
    double kE = 8.0;
    double kpV = 1.2;
    double kiV = 4.5;
    // Per-unit scaling & base frequency
    double kappa = 1.0; // Sbase / Mbase
    double wb = 376.99111843077515;
    double E_ref0 = 1.0;
    DcSourceParams dc;
    IbrLvrtParams lvrt;
};

struct IbrDualVirtualImpedance {
    double Rv = 0.0;
    double Xv = 0.0;
};

struct IbrTransferInfo {
    double Vr = 0.0;
    double Vi = 0.0;
    double Il_r = 0.0;
    double Il_i = 0.0;
    double Ir_r = 0.0;
    double Ir_i = 0.0;
    double P_left = 0.0;
    double Q_left = 0.0;
    double P_right = 0.0;
    double Q_right = 0.0;
    double Vdc_left = 0.0;
    double Vdc_right = 0.0;
    double Idc_left = 0.0;
    double Idc_right = 0.0;
    double tol = 1e-10;
    double jump = 0.0;
    int source_mode = 0;
    int target_mode = 0;
};

// Fill shared default dual-mode IBR constants and operating-point DC parameters.
void ibr_dual_fill_default_params(double rating_mva, double system_base_mva,
                                  double v_mag_pu, double p_sys_pu, double q_sys_pu,
                                  IbrDualParams& out);

int ibr_dual_f(const double x[kIbrDualNx], double vr, double vi, const double u[3],
               IbrMode mode, int online, const IbrDualParams& p,
               double dx[kIbrDualNx], const IbrDualRegime* frz = nullptr);

int ibr_dual_f_aw(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                  IbrMode mode, int online, const IbrDualParams& p,
                  double dx[kIbrDualNx], const IbrDualRegime* frz, double gain);

int ibr_dual_f_vi(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                  IbrMode mode, int online, const IbrDualParams& p,
                  double dx[kIbrDualNx], const IbrDualRegime* frz, double gain,
                  const IbrDualVirtualImpedance* vi_cfg);

int ibr_dual_current(const double x[kIbrDualNx], IbrMode mode, int online,
                     const IbrDualParams& p, double& ir_out, double& ii_out);

int ibr_dual_regime(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                    IbrMode mode, int online, const IbrDualParams& p,
                    IbrDualRegime& reg_out);

int ibr_dual_regime_vi(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                       IbrMode mode, int online, const IbrDualParams& p,
                       IbrDualRegime& reg_out,
                       const IbrDualVirtualImpedance* vi_cfg);

int ibr_dual_equilibrium_gfl(double vr, double vi, double p_sys_pu, double q_sys_pu,
                               const IbrDualParams& p, double x_out[kIbrDualNx]);

int ibr_dual_equilibrium_gfm(double vr, double vi, double p_sys_pu, double q_sys_pu,
                               const IbrDualParams& p, double x_out[kIbrDualNx]);

int ibr_dual_equilibrium_gfm_vi(double vr, double vi, double p_sys_pu, double q_sys_pu,
                                  const IbrDualParams& p, double x_out[kIbrDualNx],
                                  const IbrDualVirtualImpedance* vi_cfg);

int ibr_dual_transfer_mode(const double x[kIbrDualNx], double vr, double vi,
                           const double u[3], IbrMode source_mode, int online,
                           IbrMode target_mode, const IbrDualParams& p, double tol,
                           double xr_out[kIbrDualNx], IbrTransferInfo* info_out = nullptr);

int ibr_dual_transfer_mode_vi(const double x[kIbrDualNx], double vr, double vi,
                              const double u[3], IbrMode source_mode, int online,
                              IbrMode target_mode, const IbrDualParams& p, double tol,
                              double xr_out[kIbrDualNx], IbrTransferInfo* info_out,
                              const IbrDualVirtualImpedance* vi_cfg);

double ibr_dual_omega_pu(const double x[kIbrDualNx], double vr, double vi,
                         IbrMode mode, const IbrDualParams& p);

class IbrDualDevice : public IDevice {
public:
    IbrDualDevice(std::string id, int bus_ext, int bus_idx,
                  double rating_mva, IbrDualParams params,
                  IbrDualVirtualImpedance vi = {});

    const std::string& id() const override { return id_; }
    const std::string& kind() const override { return kind_; }
    int bus_ext() const override { return bus_ext_; }
    int bus_idx() const override { return bus_idx_; }
    int num_states() const override { return kIbrDualNx; }
    bool is_voltage_forming(IbrMode mode, int online) const override {
        return online != 0 && mode == IbrMode::GFM;
    }

    Status init_equilibrium(TerminalPhasor v0, double p_sys_pu, double q_sys_pu,
                            IbrMode initial_mode, double* x_out, double* u_out) const override;

    Status eval_rhs(const double* x, TerminalPhasor v, const DeviceRuntimeView& rt,
                    bool freeze_limiters, double* dx_out) const override;

    Status eval_network_current(const double* x, TerminalPhasor v,
                                const DeviceRuntimeView& rt,
                                CurrentPhasor& i_out) const override;

    Status update_limiter_regime(const double* x, TerminalPhasor v,
                                 const double* u_ref, IbrMode mode, int online,
                                 IbrDualRegime& regime_out) const override;

    Status transfer_mode(const double* x_left, TerminalPhasor v,
                         const double* u_ref, IbrMode source_mode, int online,
                         IbrMode target_mode, double tol,
                         double* x_right_out, IbrTransferInfo* info_out = nullptr) const;

    const IbrDualParams& params() const { return params_; }
    const IbrDualVirtualImpedance& vi() const { return vi_; }
    double rating_mva() const { return rating_mva_; }
    bool has_active_vi() const { return vi_.Rv != 0.0 || vi_.Xv != 0.0; }

private:
    std::string id_;
    std::string kind_ = "ibr_dual";
    int bus_ext_ = 0;
    int bus_idx_ = -1;
    double rating_mva_ = 100.0;
    IbrDualParams params_;
    IbrDualVirtualImpedance vi_;
};

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_IBR_DUAL_H
