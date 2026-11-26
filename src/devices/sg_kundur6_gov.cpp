#include "devices/sg_kundur6_gov.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gfl::dev {

namespace {

constexpr double kPllRecoverS = 1.0;
constexpr double kPllKneeFrac = 0.90;

inline double pll_knee(double a) {
    if (a >= 1.0) return 0.0;
    if (a <= kPllKneeFrac) return 1.0;
    const double u = (a - kPllKneeFrac) / (1.0 - kPllKneeFrac);
    return 1.0 - u * u * (3.0 - 2.0 * u);
}

inline void pll_step(double phase_bus, double theta_hat, double nu_hat, double nu_lim,
                     double phase_limit, double kp, double ki,
                     double& theta_dot, double& nu_dot) {
    double e_pll = wrap_angle_pi(phase_bus - theta_hat);
    if (e_pll > phase_limit) e_pll = phase_limit;
    if (e_pll < -phase_limit) e_pll = -phase_limit;
    nu_dot = ki * e_pll;
    if (nu_hat >= 0.0) {
        if (nu_dot > 0.0) nu_dot *= pll_knee(nu_lim > 0.0 ? nu_hat / nu_lim : 1.0);
        if (nu_hat > nu_lim) nu_dot = -(nu_hat - nu_lim) / kPllRecoverS;
    } else {
        if (nu_dot < 0.0) nu_dot *= pll_knee(nu_lim > 0.0 ? -nu_hat / nu_lim : 1.0);
        if (nu_hat < -nu_lim) nu_dot = -(nu_hat + nu_lim) / kPllRecoverS;
    }
    theta_dot = nu_hat + kp * e_pll;
}

bool finite_array(const double* a, int n) {
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(a[i])) return false;
    }
    return true;
}

int check_control_state(const double* x, const SgKundur6PlantParams& p) {
    if (!x || !finite_array(x, 11) || x[1] <= p.control.omega_min_pu) return ERR_INPUT;
    const double tol = 1e-10 * std::max(1.0, p.control.Pmax_pu);
    if (x[6] < -tol || x[6] > p.control.Pmax_pu + tol ||
        x[7] < -tol || x[7] > p.control.Pmax_pu + tol)
        return ERR_INPUT;
    if (std::fabs(x[9]) > 8.0 * p.control.pll_frequency_limit_pu * p.machine.omega_base_rad + 1e-9)
        return ERR_INPUT;
    return OK;
}

int check_inputs(const SgKundur6Inputs& u, const SgKundur6PlantParams& p) {
    if (!std::isfinite(u.P_ref_system_pu) || !std::isfinite(u.Efd) ||
        !std::isfinite(u.external_trim_system_pu))
        return ERR_INPUT;
    const double ref = u.P_ref_system_pu * p.system_base_MVA / p.machine.Mbase_MVA;
    if (ref < 0.0 || ref > p.control.Pmax_pu) return ERR_INPUT;
    if (p.control.trim_owner != SG_TRIM_EXTERNAL && u.external_trim_system_pu != 0.0)
        return ERR_INPUT;
    return OK;
}

int evaluate_impl(const double* x, double Vr, double Vi, const SgKundur6Inputs& u, int online,
                  const SgKundur6PlantParams& p, double* dx, SgKundur6PlantObs* out) {
    if (check_control_state(x, p) != OK || check_inputs(u, p) != OK ||
        (online != 0 && online != 1) || !std::isfinite(Vr) || !std::isfinite(Vi))
        return ERR_INPUT;
    const auto& cp = p.control;
    const auto& mp = p.machine;
    const double ks = p.system_base_MVA / mp.Mbase_MVA;
    const double kv = p.system_voltage_base_kV / mp.Vbase_kV;
    const double w = x[1];
    const double loss = cp.no_load_loss_pu * w * w;
    const double tm = (x[7] - loss) / w;
    SgKundur6MachineObs o;
    if (sg_kundur6_machine_observe(x, Vr * kv, Vi * kv, tm, u.Efd, online, mp, o) != OK ||
        sg_kundur6_machine_f(x, Vr * kv, Vi * kv, tm, u.Efd, online, mp, dx) != OK)
        return ERR_INPUT;

    const double bus_mag = std::hypot(Vr, Vi);
    if (!std::isfinite(bus_mag) || bus_mag <= 1e-12) return ERR_INPUT;
    const double nu_lim = cp.pll_frequency_limit_pu * mp.omega_base_rad;
    pll_step(std::atan2(Vi, Vr), x[8], x[9], nu_lim, cp.pll_phase_limit_rad,
             cp.pll_Kp_rad_s, cp.pll_Ki_rad_s2, dx[8], dx[9]);

    double raw = 0.0;
    if (online) {
        double trim = 0.0;
        if (cp.trim_owner == SG_TRIM_EMBEDDED && cp.agc_Ki > 0.0)
            trim = std::max(-cp.agc_max_trim, std::min(cp.agc_max_trim, x[10]));
        if (cp.trim_owner == SG_TRIM_EXTERNAL)
            trim = u.external_trim_system_pu * ks;
        raw = u.P_ref_system_pu * ks + trim + cp.no_load_loss_pu - cp.K_online_droop * (w - 1.0);
    } else {
        if (!o.machine_phase_rate_valid) return ERR_INPUT;
        const double omega_hat = 1.0 + x[9] / mp.omega_base_rad;
        const double omega_terminal = 1.0 + o.machine_phase_rate_rad_s / mp.omega_base_rad;
        const double phase_error = wrap_angle_pi(x[8] - std::atan2(o.Vmachine_i, o.Vmachine_r));
        raw = cp.no_load_loss_pu * omega_hat * omega_hat +
              cp.Komega * (omega_hat - omega_terminal) + cp.Ktheta * phase_error;
    }
    const double pc = std::max(0.0, std::min(cp.Pmax_pu, raw));
    dx[6] = (pc - x[6]) / cp.Tsv_s;
    dx[7] = (x[6] - x[7]) / cp.Tch_s;
    dx[10] = 0.0;
    if (online && cp.trim_owner == SG_TRIM_EMBEDDED && cp.agc_Ki > 0.0 && cp.agc_max_trim > 0.0) {
        double d = cp.agc_Ki * (1.0 - w);
        if (d > 0.0) {
            d *= pll_knee(std::max(0.0, x[10]) / cp.agc_max_trim);
            d *= pll_knee(std::max(0.0, raw) / cp.Pmax_pu);
        } else if (d < 0.0) {
            d *= pll_knee(std::max(0.0, -x[10]) / cp.agc_max_trim);
            d *= pll_knee(std::max(0.0, 1.0 - raw / cp.Pmax_pu));
        }
        if (x[10] > cp.agc_max_trim) d = -(x[10] - cp.agc_max_trim) / kPllRecoverS;
        if (x[10] < -cp.agc_max_trim) d = -(x[10] + cp.agc_max_trim) / kPllRecoverS;
        dx[10] = d;
    }
    if (!finite_array(dx, 11)) return ERR_INPUT;

    if (out) {
        SgKundur6PlantObs r{};
        r.machine = o;
        r.Pt_system_pu = o.Pt / ks;
        r.Qt_system_pu = o.Qt / ks;
        r.Pm_system_pu = x[7] / ks;
        r.Ir_system_pu = o.Ir * kv / ks;
        r.Ii_system_pu = o.Ii * kv / ks;
        r.Vmachine_r_system_pu = o.Vmachine_r / kv;
        r.Vmachine_i_system_pu = o.Vmachine_i / kv;
        r.governor_headroom_system_pu = (cp.Pmax_pu - x[7]) / ks;
        if (o.machine_phase_rate_valid) {
            r.frequency_machine_Hz = mp.fbase_Hz + o.machine_phase_rate_rad_s / (2.0 * std::acos(-1.0));
            r.frequency_machine_valid = 1;
        }
        *out = r;
    }
    return OK;
}

} // namespace

int sg_kundur6_plant_validate(const SgKundur6PlantParams& p) {
    if (sg_kundur6_machine_validate(p.machine) != OK) return ERR_INPUT;
    const auto& c = p.control;
    const double ks = p.system_base_MVA / p.machine.Mbase_MVA;
    const double kv = p.system_voltage_base_kV / p.machine.Vbase_kV;
    if (!std::isfinite(ks) || ks <= 0.0 || !std::isfinite(kv) || kv <= 0.0 ||
        !std::isfinite(kv / ks) || kv / ks <= 0.0)
        return ERR_INPUT;
    const double positive[] = {p.system_base_MVA, p.system_voltage_base_kV, c.Pmax_pu, c.Tsv_s, c.Tch_s,
                               c.pll_phase_limit_rad, c.pll_frequency_limit_pu, c.omega_min_pu};
    for (double v : positive) {
        if (!std::isfinite(v) || v <= 0.0) return ERR_INPUT;
    }
    const double nonnegative[] = {c.no_load_loss_pu, c.Komega, c.Ktheta, c.K_online_droop,
                                  c.pll_Kp_rad_s, c.pll_Ki_rad_s2, c.agc_Ki, c.agc_max_trim};
    for (double v : nonnegative) {
        if (!std::isfinite(v) || v < 0.0) return ERR_INPUT;
    }
    if (c.omega_min_pu >= 1.0 || c.no_load_loss_pu >= c.Pmax_pu || c.reserved != 0 ||
        c.trim_owner > SG_TRIM_EXTERNAL)
        return ERR_INPUT;
    if (c.trim_owner != SG_TRIM_EMBEDDED && c.agc_Ki != 0.0) return ERR_INPUT;
    if (c.agc_Ki > 0.0 && c.agc_max_trim <= 0.0) return ERR_INPUT;
    return OK;
}

int sg_kundur6_plant_f(const double x[11], double Vr, double Vi,
                       const SgKundur6Inputs& u, int online,
                       const SgKundur6PlantParams& p, double dx[11]) {
    if (!dx || sg_kundur6_plant_validate(p) != OK) return ERR_INPUT;
    double r[11];
    const int rc = evaluate_impl(x, Vr, Vi, u, online, p, r, nullptr);
    if (rc == OK) std::copy(r, r + 11, dx);
    return rc;
}

int sg_kundur6_plant_current(const double x[11], double Vr, double Vi, int online,
                             const SgKundur6PlantParams& p, double& Ir, double& Ii) {
    if (sg_kundur6_plant_validate(p) != OK) return ERR_INPUT;
    const double kv = p.system_voltage_base_kV / p.machine.Vbase_kV;
    const double ki = p.machine.Mbase_MVA / p.system_base_MVA * kv;
    double ir = 0.0, ii = 0.0;
    const int rc = sg_kundur6_machine_current(x, Vr * kv, Vi * kv, online, p.machine, ir, ii);
    if (rc != OK) return rc;
    const double sr = ir * ki, si = ii * ki;
    if (!std::isfinite(sr) || !std::isfinite(si)) return ERR_INPUT;
    Ir = sr;
    Ii = si;
    return OK;
}

int sg_kundur6_plant_observe(const double x[11], double Vr, double Vi,
                             const SgKundur6Inputs& u, int online,
                             const SgKundur6PlantParams& p, SgKundur6PlantObs& o) {
    if (sg_kundur6_plant_validate(p) != OK) return ERR_INPUT;
    double dx[11];
    return evaluate_impl(x, Vr, Vi, u, online, p, dx, &o);
}

int sg_kundur6_plant_equilibrium(double Vr, double Vi, double P, double Q,
                                 const SgKundur6PlantParams& p,
                                 double x[11], SgKundur6Inputs& u0) {
    if (!x || sg_kundur6_plant_validate(p) != OK) return ERR_INPUT;
    const double ks = p.system_base_MVA / p.machine.Mbase_MVA;
    const double kv = p.system_voltage_base_kV / p.machine.Vbase_kV;
    double r[11] = {};
    double efd = 0.0, tm = 0.0;
    if (sg_kundur6_machine_equilibrium(Vr * kv, Vi * kv, P * ks, Q * ks, p.machine, r, efd, tm) != OK)
        return ERR_INPUT;
    SgKundur6Inputs u{tm / ks, efd, 0.0};
    r[6] = r[7] = tm + p.control.no_load_loss_pu;
    r[8] = std::atan2(Vi, Vr);
    double dx[11];
    if (evaluate_impl(r, Vr, Vi, u, 1, p, dx, nullptr) != OK) return ERR_INPUT;
    for (double v : dx) {
        if (std::fabs(v) > 1e-9) return ERR_INPUT;
    }
    std::copy(r, r + 11, x);
    u0 = u;
    return OK;
}

int sg_kundur6_plant_sync(const SgKundur6PlantObs& o,
                          double Vr, double Vi, double bus_frequency_Hz,
                          int bus_frequency_valid, const SgKundur6SyncLimits& l,
                          SgKundur6SyncResult& result) {
    if (!std::isfinite(Vr) || !std::isfinite(Vi) ||
        !std::isfinite(l.voltage_system_pu) || l.voltage_system_pu < 0.0 ||
        !std::isfinite(l.angle_rad) || l.angle_rad < 0.0 ||
        !std::isfinite(l.frequency_Hz) || l.frequency_Hz < 0.0 ||
        (bus_frequency_valid != 0 && bus_frequency_valid != 1))
        return ERR_INPUT;
    SgKundur6SyncResult r{};
    const double mr = o.Vmachine_r_system_pu, mi = o.Vmachine_i_system_pu;
    if (!std::isfinite(mr) || !std::isfinite(mi)) return ERR_INPUT;
    const double magm = std::hypot(mr, mi), magb = std::hypot(Vr, Vi);
    r.delta_voltage_system_pu = std::fabs(magm - magb);
    r.delta_angle_rad = std::fabs(wrap_angle_pi(std::atan2(mi, mr) - std::atan2(Vi, Vr)));
    if (bus_frequency_valid && o.frequency_machine_valid &&
        std::isfinite(bus_frequency_Hz) && std::isfinite(o.frequency_machine_Hz) &&
        magm > 1e-12 && magb > 1e-12) {
        r.measurement_valid = 1;
        r.delta_frequency_Hz = std::fabs(o.frequency_machine_Hz - bus_frequency_Hz);
        r.permitted = (r.delta_voltage_system_pu <= l.voltage_system_pu &&
                       r.delta_angle_rad <= l.angle_rad &&
                       r.delta_frequency_Hz <= l.frequency_Hz) ? 1 : 0;
    }
    result = r;
    return OK;
}

SgKundur6Device::SgKundur6Device(std::string id, int bus_ext, int bus_idx, SgKundur6PlantParams params)
    : id_(std::move(id)), bus_ext_(bus_ext), bus_idx_(bus_idx), params_(params) {
    sg_kundur6_machine_derive(params_.machine);
}

Status SgKundur6Device::init_equilibrium(TerminalPhasor v0, double p_sys_pu, double q_sys_pu,
                                         IbrMode, double* x_out, double* u_out) const {
    if (!x_out || !u_out) return ERR_INPUT;
    SgKundur6Inputs u0{};
    const int rc = sg_kundur6_plant_equilibrium(v0.vr, v0.vi, p_sys_pu, q_sys_pu, params_, x_out, u0);
    if (rc != OK) return static_cast<Status>(rc);
    u_out[0] = u0.P_ref_system_pu;
    u_out[1] = u0.Efd;
    return OK;
}

Status SgKundur6Device::eval_rhs(const double* x, TerminalPhasor v, const DeviceRuntimeView& rt,
                                 bool, double* dx_out) const {
    if (!x || !dx_out || !rt.u_ref || rt.n_u < 2) return ERR_INPUT;
    const SgKundur6Inputs u{rt.u_ref[0], rt.u_ref[1], (rt.n_u >= 3) ? rt.u_ref[2] : 0.0};
    return static_cast<Status>(sg_kundur6_plant_f(x, v.vr, v.vi, u, rt.online, params_, dx_out));
}

Status SgKundur6Device::eval_network_current(const double* x, TerminalPhasor v,
                                             const DeviceRuntimeView& rt,
                                             CurrentPhasor& i_out) const {
    if (!x) return ERR_INPUT;
    return static_cast<Status>(sg_kundur6_plant_current(x, v.vr, v.vi, rt.online, params_,
                                                        i_out.ir, i_out.ii));
}

double SgKundur6Device::reference_cap(const double* x, double external_trim, double margin) const {
    if (!x || !std::isfinite(x[1]) || !std::isfinite(external_trim) || !std::isfinite(margin))
        return std::numeric_limits<double>::quiet_NaN();
    double trim = 0.0;
    if (params_.control.trim_owner == SG_TRIM_EXTERNAL) trim = external_trim;
    if (params_.control.trim_owner == SG_TRIM_EMBEDDED) {
        trim = system_scale() * std::max(-params_.control.agc_max_trim,
                                         std::min(params_.control.agc_max_trim, x[10]));
    }
    return std::max(0.0, std::min(pmax_sys(),
        pmax_sys() - loss0_sys() + droop_sys() * (x[1] - 1.0) - trim - margin));
}

bool SgKundur6Device::trim_bounds(const double* x, double pref_sys, double margin,
                                  double& lo, double& hi) const {
    if (!x || !std::isfinite(x[1]) || x[1] <= params_.control.omega_min_pu ||
        !std::isfinite(pref_sys) || !std::isfinite(margin) || margin < 0.0 ||
        pref_sys < 0.0 || pref_sys > pmax_sys())
        return false;
    const double base = pref_sys + loss0_sys() - droop_sys() * (x[1] - 1.0);
    if (margin > pmax_sys() || !std::isfinite(base)) return false;
    lo = -std::max(0.0, base);
    hi = std::max(0.0, pmax_sys() - margin - base);
    return true;
}

bool SgKundur6Device::reference_affine(const double* x, double vr, double vi,
                                       double external_trim, double& gain, double& offset) const {
    if (!x || !std::isfinite(x[1]) || x[1] <= params_.control.omega_min_pu ||
        !std::isfinite(external_trim))
        return false;
    double ir = 0.0, ii = 0.0;
    if (sg_kundur6_plant_current(x, vr, vi, 1, params_, ir, ii) != OK) return false;
    const double scale = system_scale();
    const double kv = params_.system_voltage_base_kV / params_.machine.Vbase_kV;
    const double copper = params_.machine.Ra * (ir * ir + ii * ii) / (scale * kv * kv);
    const double w = x[1];
    double trim = 0.0;
    if (params_.control.trim_owner == SG_TRIM_EXTERNAL) trim = external_trim;
    if (params_.control.trim_owner == SG_TRIM_EMBEDDED) {
        trim = scale * std::max(-params_.control.agc_max_trim,
                                std::min(params_.control.agc_max_trim, x[10]));
    }
    const double value = w * (copper + params_.machine.D * scale * (w - 1.0)) +
                         loss0_sys() * (w * w - 1.0) + droop_sys() * (w - 1.0) - trim;
    if (!std::isfinite(value)) return false;
    gain = w;
    offset = value;
    return true;
}

bool SgKundur6Device::current_jacobian(const double* x, int online, double a[4]) const {
    double ir0 = 0.0, ii0 = 0.0, ir1 = 0.0, ii1 = 0.0, ir2 = 0.0, ii2 = 0.0;
    if (sg_kundur6_plant_current(x, 0.0, 0.0, online, params_, ir0, ii0) != OK ||
        sg_kundur6_plant_current(x, 1.0, 0.0, online, params_, ir1, ii1) != OK ||
        sg_kundur6_plant_current(x, 0.0, 1.0, online, params_, ir2, ii2) != OK)
        return false;
    a[0] = ir1 - ir0;
    a[1] = ir2 - ir0;
    a[2] = ii1 - ii0;
    a[3] = ii2 - ii0;
    return true;
}

} // namespace gfl::dev
