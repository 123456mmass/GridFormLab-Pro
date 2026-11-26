#include "devices/sg_kundur6_exc.h"

#include <algorithm>
#include <cmath>

namespace gfl::dev {

namespace {

constexpr double kMaxVoltageSystemPu = 100.0;
constexpr double kMaxMeasuredSystemPu = 1.0e4;
constexpr double kMaxEfdMachinePu = 1.0e4;
constexpr double kMaxScale = 1.0e6;

inline bool pos_fin(double v) { return std::isfinite(v) && v > 0.0; }

bool params_valid(const SgExcitationParams& p) {
    const double finite[] = {p.Kp, p.Ki, p.Ta, p.Tt, p.Emin, p.Emax, p.R,
                             p.Efd0, p.Vref, p.kv, p.g_oc};
    for (double v : finite) {
        if (!std::isfinite(v)) return false;
    }
    if (!pos_fin(p.Kp) || !pos_fin(p.Ki) || !pos_fin(p.Ta) || !pos_fin(p.Tt) ||
        !pos_fin(p.R) || !pos_fin(p.kv) || !pos_fin(p.g_oc) || !pos_fin(p.Vref))
        return false;
    if (p.Emin < 0.0 || p.Emax <= p.Emin) return false;
    if (p.Efd0 < p.Emin || p.Efd0 > p.Emax) return false;
    if (p.Emax > kMaxEfdMachinePu || p.Vref > kMaxVoltageSystemPu) return false;
    return true;
}

} // namespace

bool excitation_init(const SgExcitationDef& def, const SgKundur6PlantParams& plant,
                     double Vr, double Vi, double Efd0,
                     SgExcitationParams& out, double x[2], std::string& error) {
    error.clear();
    if (!x) {
        error = "excitation state output null";
        return false;
    }
    if (!pos_fin(def.Kp_goc) || !pos_fin(def.Ki_goc_per_s) || !pos_fin(def.Ta_s) ||
        !pos_fin(def.Tt_s) || !pos_fin(def.Emax_factor) || !pos_fin(def.rate_factor_per_s) ||
        !std::isfinite(def.Emin_pu) || def.Emin_pu != 0.0) {
        error = "invalid excitation parameters";
        return false;
    }
    const auto& m = plant.machine;
    if (!pos_fin(m.Vbase_kV) || !pos_fin(m.Lad) || !pos_fin(m.Ladu) ||
        !pos_fin(plant.system_voltage_base_kV)) {
        error = "invalid excitation voltage bases";
        return false;
    }
    if (!std::isfinite(Vr) || !std::isfinite(Vi)) {
        error = "non-finite PF bus voltage";
        return false;
    }
    const double vref = std::hypot(Vr, Vi);
    if (!pos_fin(vref) || vref > kMaxVoltageSystemPu) {
        error = "PF bus voltage out of domain";
        return false;
    }
    const double kv = m.Vbase_kV / plant.system_voltage_base_kV;
    const double g_oc = (m.Lad / m.Ladu) * kv;
    if (!pos_fin(kv) || kv > kMaxScale || !pos_fin(g_oc) || g_oc > kMaxScale) {
        error = "excitation kv/g_oc out of domain";
        return false;
    }
    if (!std::isfinite(Efd0) || Efd0 < 0.0 || Efd0 > kMaxEfdMachinePu) {
        error = "Efd0 out of domain";
        return false;
    }
    const double ebar = std::max(Efd0, vref / g_oc);
    const double emax = def.Emax_factor * ebar;
    const double rate = def.rate_factor_per_s * ebar;
    if (!pos_fin(ebar) || !pos_fin(emax) || !pos_fin(rate) || emax > kMaxEfdMachinePu) {
        error = "excitation authority out of domain";
        return false;
    }
    if (Efd0 < def.Emin_pu || Efd0 > emax) {
        error = "PF Efd0 outside actuator authority";
        return false;
    }
    SgExcitationParams p;
    p.Kp = def.Kp_goc / g_oc;
    p.Ki = def.Ki_goc_per_s / g_oc;
    p.Ta = def.Ta_s;
    p.Tt = def.Tt_s;
    p.Emin = def.Emin_pu;
    p.Emax = emax;
    p.R = rate;
    p.Efd0 = Efd0;
    p.Vref = vref;
    p.kv = kv;
    p.g_oc = g_oc;
    if (!params_valid(p) || p.Kp > kMaxScale || p.Ki > kMaxScale) {
        error = "resolved excitation gains out of domain";
        return false;
    }
    out = p;
    x[0] = 0.0;
    x[1] = Efd0;
    return true;
}

bool excitation_eval(const SgExcitationParams& p, const double x[2],
                     const double sg_x[11], double Vr, double Vi,
                     int online, SgExcitationObs& out, double v_pss) {
    if (!x || (online != 0 && online != 1)) return false;
    if (!std::isfinite(v_pss)) return false;
    if (!std::isfinite(x[0]) || !std::isfinite(x[1]) ||
        std::fabs(x[0]) > kMaxEfdMachinePu || std::fabs(x[1]) > kMaxEfdMachinePu)
        return false;
    if (!std::isfinite(Vr) || !std::isfinite(Vi)) return false;
    const double bus_mag = std::hypot(Vr, Vi);
    if (!std::isfinite(bus_mag) || bus_mag > kMaxVoltageSystemPu) return false;

    SgExcitationObs obs{};
    obs.reference = online ? (p.Vref + v_pss) : bus_mag;
    if (online) {
        obs.measured = bus_mag;
    } else {
        if (!sg_x || !std::isfinite(sg_x[4]) || !std::isfinite(sg_x[5])) return false;
        obs.measured = p.kv * std::hypot(sg_x[4], sg_x[5]);
        if (!std::isfinite(obs.measured) || obs.measured > kMaxMeasuredSystemPu) return false;
    }
    obs.error = obs.reference - obs.measured;
    obs.raw = p.Efd0 + p.Kp * obs.error + x[0];
    obs.limited = std::min(std::max(obs.raw, p.Emin), p.Emax);
    const double demanded_rate = (obs.limited - x[1]) / p.Ta;
    obs.d_efd = std::min(std::max(demanded_rate, -p.R), p.R);
    obs.realized = x[1] + p.Ta * obs.d_efd;
    obs.d_eta = p.Ki * obs.error + (obs.realized - obs.raw) / p.Tt;
    obs.amplitude_limited = (obs.limited != obs.raw) ? 1 : 0;
    obs.rate_limited = (obs.d_efd != demanded_rate) ? 1 : 0;

    const double results[] = {obs.reference, obs.measured, obs.error, obs.raw,
                              obs.limited, obs.realized, obs.d_eta, obs.d_efd};
    for (double v : results) {
        if (!std::isfinite(v)) return false;
    }
    out = obs;
    return true;
}

bool excitation_accepted(const SgExcitationParams& p, const double x[2], double tol) {
    if (!x || !params_valid(p) || !std::isfinite(tol) || tol < 0.0) return false;
    if (!std::isfinite(x[0]) || !std::isfinite(x[1])) return false;
    if (std::fabs(x[0]) > kMaxEfdMachinePu || std::fabs(x[1]) > kMaxEfdMachinePu) return false;
    if (x[1] < p.Emin - tol || x[1] > p.Emax + tol) return false;
    return true;
}

} // namespace gfl::dev
