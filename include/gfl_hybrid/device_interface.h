#ifndef GFL_HYBRID_DEVICE_INTERFACE_H
#define GFL_HYBRID_DEVICE_INTERFACE_H

#include "gfl_hybrid/types.h"

#include <string>

namespace gfl {

struct IbrDualRegime {
    int sat = 0;
    int hold_d = 0;
    int hold_q = 0;
};

struct DeviceRuntimeView {
    int online = 1;
    IbrMode mode = IbrMode::GFL;
    const double* u_ref = nullptr; // pointer to live references
    int n_u = 0;
    IbrDualRegime regime{};
    double gfm_aw_gain = 0.0;
};

// Standard interface implemented by every dynamical device connected to a bus.
class IDevice {
public:
    virtual ~IDevice() = default;

    virtual const std::string& id() const = 0;
    virtual const std::string& kind() const = 0;
    virtual int bus_ext() const = 0;
    virtual int bus_idx() const = 0;
    virtual int num_states() const = 0;
    virtual bool is_voltage_forming(IbrMode mode, int online) const = 0;

    virtual Status init_equilibrium(TerminalPhasor v0, double p_sys_pu, double q_sys_pu,
                                    IbrMode initial_mode, double* x_out, double* u_out) const = 0;

    virtual Status eval_rhs(const double* x, TerminalPhasor v, const DeviceRuntimeView& rt,
                            bool freeze_limiters, double* dx_out) const = 0;

    virtual Status eval_network_current(const double* x, TerminalPhasor v,
                                        const DeviceRuntimeView& rt,
                                        CurrentPhasor& i_out) const = 0;

    virtual Status update_limiter_regime(const double* x, TerminalPhasor v,
                                         const double* u_ref, IbrMode mode, int online,
                                         IbrDualRegime& regime_out) const = 0;
};

} // namespace gfl

#endif // GFL_HYBRID_DEVICE_INTERFACE_H
