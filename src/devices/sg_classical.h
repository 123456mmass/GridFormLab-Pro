#ifndef GFL_HYBRID_DEVICES_SG_CLASSICAL_H
#define GFL_HYBRID_DEVICES_SG_CLASSICAL_H

#include "gfl_hybrid/device_interface.h"

#include <string>

namespace gfl::dev {

struct SgClassicalParams {
    double H = 5.0;      // system-base inertia constant [s]
    double D = 0.0;      // damping [pu on system base]
    double Xdp = 0.25;   // transient reactance [pu on system base]
    double ws = 376.99111843077515; // 2 * pi * 60
};

class SgClassicalDevice : public IDevice {
public:
    SgClassicalDevice(std::string id, int bus_ext, int bus_idx, SgClassicalParams params);

    const std::string& id() const override { return id_; }
    const std::string& kind() const override { return kind_; }
    int bus_ext() const override { return bus_ext_; }
    int bus_idx() const override { return bus_idx_; }
    int num_states() const override { return 2; }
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

    const SgClassicalParams& params() const { return params_; }

private:
    std::string id_;
    std::string kind_ = "sg_classical";
    int bus_ext_ = 0;
    int bus_idx_ = -1;
    SgClassicalParams params_;
};

void sg_classical_eval(const SgClassicalParams& p, const double x2[2],
                       double Vr, double Vi, double Pm, double Emag, int online,
                       double f2[2], double* Iir, double* Iii);

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_SG_CLASSICAL_H
