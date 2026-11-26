#include "devices/sg_classical.h"

#include <cmath>
#include <complex>

namespace gfl::dev {

void sg_classical_eval(const SgClassicalParams& p, const double x2[2],
                       double Vr, double Vi, double Pm, double Emag, int online,
                       double f2[2], double* Iir, double* Iii) {
    using cdouble = std::complex<double>;
    const double delta = x2[0];
    const double w = x2[1];
    double Pe = 0.0, ir = 0.0, ii = 0.0;
    if (online != 0) {
        const cdouble V(Vr, Vi);
        const cdouble E = Emag * std::exp(cdouble(0.0, delta));
        const cdouble Ib = (E - V) / cdouble(0.0, p.Xdp);
        Pe = (V * std::conj(Ib)).real();
        ir = Ib.real();
        ii = Ib.imag();
    }
    if (f2) {
        f2[0] = p.ws * (w - 1.0);
        f2[1] = (Pm - Pe - p.D * (w - 1.0)) / (2.0 * p.H);
    }
    if (Iir) *Iir = ir;
    if (Iii) *Iii = ii;
}

SgClassicalDevice::SgClassicalDevice(std::string id, int bus_ext, int bus_idx,
                                     SgClassicalParams params)
    : id_(std::move(id)), bus_ext_(bus_ext), bus_idx_(bus_idx), params_(params) {}

Status SgClassicalDevice::init_equilibrium(TerminalPhasor v0, double p_sys_pu, double q_sys_pu,
                                           IbrMode, double* x_out, double* u_out) const {
    using cdouble = std::complex<double>;
    if (!x_out || !u_out) return ERR_INPUT;
    const cdouble V0(v0.vr, v0.vi);
    if (std::abs(V0) <= 1e-12) return ERR_INPUT;
    const cdouble Ig0 = std::conj(cdouble(p_sys_pu, q_sys_pu) / V0);
    const cdouble E0 = V0 + cdouble(0.0, params_.Xdp) * Ig0;
    x_out[0] = std::arg(E0);
    x_out[1] = 1.0;
    u_out[0] = p_sys_pu;
    u_out[1] = std::abs(E0);
    return OK;
}

Status SgClassicalDevice::eval_rhs(const double* x, TerminalPhasor v,
                                   const DeviceRuntimeView& rt,
                                   bool, double* dx_out) const {
    if (!x || !dx_out || !rt.u_ref || rt.n_u < 2) return ERR_INPUT;
    sg_classical_eval(params_, x, v.vr, v.vi, rt.u_ref[0], rt.u_ref[1], rt.online, dx_out, nullptr, nullptr);
    return (std::isfinite(dx_out[0]) && std::isfinite(dx_out[1])) ? OK : ERR_DOMAIN;
}

Status SgClassicalDevice::eval_network_current(const double* x, TerminalPhasor v,
                                               const DeviceRuntimeView& rt,
                                               CurrentPhasor& i_out) const {
    if (!x || !rt.u_ref || rt.n_u < 2) return ERR_INPUT;
    sg_classical_eval(params_, x, v.vr, v.vi, rt.u_ref[0], rt.u_ref[1], rt.online, nullptr, &i_out.ir, &i_out.ii);
    return (std::isfinite(i_out.ir) && std::isfinite(i_out.ii)) ? OK : ERR_DOMAIN;
}

} // namespace gfl::dev
