#include "devices/ibr_dual.h"

#include <cmath>
#include <complex>

namespace gfl::dev {

namespace {

using cdouble = std::complex<double>;
constexpr double kTwoPi60 = 2.0 * 3.14159265358979323846 * 60.0;

inline bool valid_vi(const IbrDualVirtualImpedance* vi) {
    return !vi || (std::isfinite(vi->Rv) && vi->Rv >= 0.0 &&
                   std::isfinite(vi->Xv) && vi->Xv >= 0.0);
}

inline bool active_vi(const IbrDualVirtualImpedance* vi) {
    return vi && (vi->Rv != 0.0 || vi->Xv != 0.0);
}

inline bool valid_vi_kappa(const IbrDualParams& p) {
    return std::isfinite(p.kappa) && p.kappa > 0.0;
}

inline void gfm_voltage_error(double E, double id, double iq,
                              double vd, double vq,
                              const IbrDualVirtualImpedance& vi,
                              double& evd, double& evq) {
    const double vdref = E - vi.Rv * id + vi.Xv * iq;
    const double vqref = -vi.Rv * iq - vi.Xv * id;
    evd = vdref - vd;
    evq = vqref - vq;
}

inline void limit_i(double a, double b, double m,
                    double& ar, double& br, int& sat) {
    const double r = std::hypot(a, b);
    sat = (r > m) ? 1 : 0;
    if (sat) {
        ar = a * m / r;
        br = b * m / r;
    } else {
        ar = a;
        br = b;
    }
}

inline void limit_i_q_priority(double a, double b, double m,
                               double& ar, double& br, int& sat) {
    const double r = std::hypot(a, b);
    sat = (r > m) ? 1 : 0;
    if (!sat) {
        ar = a;
        br = b;
        return;
    }
    br = (b > m) ? m : ((b < -m) ? -m : b);
    const double dcap = std::sqrt(std::max(0.0, m * m - br * br));
    ar = (a > dcap) ? dcap : ((a < -dcap) ? -dcap : a);
}

inline double conditional_hold(double e, double direction_gain, double ri, int sat) {
    const int held = sat && (direction_gain * e * ri > 0.0);
    return held ? 0.0 : e;
}

int gfl_rhs(const double x11[11], double vr, double vi,
            const double u[2], const IbrDualParams& p,
            double dx11[11], IbrDualRegime* reg,
            const IbrDualRegime* frz) {
    const cdouble V(vr, vi);
    const double id = x11[0], iq = x11[1];
    const double vdc = x11[2], th = x11[3];
    const double xiPLL = x11[4], xiP = x11[5], xiQ = x11[6],
                 xiId = x11[7], xiIq = x11[8];
    const double k = p.kappa, wb = p.wb;
    const cdouble Vdq = V * std::polar(1.0, -th);
    const double vd = Vdq.real(), vq = Vdq.imag();
    const cdouble I = cdouble(id, iq) * std::polar(1.0, th) / k;
    const cdouble S = V * std::conj(I);
    const double Pinv = k * S.real(), Qinv = k * S.imag();
    const double dw = p.kpPLL * vq + p.kiPLL * xiPLL;
    const double w = 1.0 + dw / wb;
    const double eP = k * u[0] - Pinv, eQ = k * u[1] - Qinv;
    const double idref_raw = p.kpP * eP + p.kiP * xiP;
    double iqref_raw = -(p.kpQ * eQ + p.kiQ * xiQ);
    double idref = 0.0, iqref = 0.0;
    int sat = 0;
    if (p.lvrt.enabled) {
        const double vm = std::hypot(vd, vq);
        if (vm < p.lvrt.v_on_pu) {
            const double dv = std::max(0.0, (1.0 - p.lvrt.v_deadband_pu) - vm);
            // Negative iq injects capacitive reactive power Q = -vd * iq > 0
            iqref_raw -= p.lvrt.k_qv * dv;
            if (p.lvrt.q_priority) {
                limit_i_q_priority(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
            } else {
                limit_i(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
            }
        } else {
            limit_i(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
        }
    } else {
        limit_i(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
    }
    const double ri_d = idref_raw - idref, ri_q = iqref_raw - iqref;
    double dh_d = conditional_hold(eP, p.kiP, ri_d, sat);
    double dh_q = conditional_hold(eQ, -p.kiQ, ri_q, sat);
    if (frz) {
        dh_d = frz->hold_d ? 0.0 : eP;
        dh_q = frz->hold_q ? 0.0 : eQ;
    }
    if (reg) {
        reg->sat = sat;
        reg->hold_d = sat && (p.kiP * eP * ri_d > 0.0);
        reg->hold_q = sat && (-p.kiQ * eQ * ri_q > 0.0);
    }
    const double ed = idref - id, eq = iqref - iq;
    const double vcd = vd + p.Rf * id - w * p.Lf * iq + p.kpI * ed + p.kiI * xiId;
    const double vcq = vq + p.Rf * iq + w * p.Lf * id + p.kpI * eq + p.kiI * xiIq;
    const double P_ac = vcd * id + vcq * iq;
    double dcr[2];
    const int rc_dc = dc_source_rhs(vdc, x11[10], P_ac, p.dc, dcr);
    if (rc_dc != OK) return rc_dc;
    dx11[0] = (vcd - vd - p.Rf * id + w * p.Lf * iq) / (p.Lf / wb);
    dx11[1] = (vcq - vq - p.Rf * iq - w * p.Lf * id) / (p.Lf / wb);
    dx11[2] = dcr[0];
    dx11[3] = dw;
    dx11[4] = vq;
    dx11[5] = dh_d;
    dx11[6] = dh_q;
    dx11[7] = ed;
    dx11[8] = eq;
    dx11[9] = 0.0;
    dx11[10] = dcr[1];
    for (int j = 0; j < 11; ++j) {
        if (!std::isfinite(dx11[j])) return ERR_INTERNAL;
    }
    return OK;
}

int gfm_rhs(const double x11[11], double vr, double vi,
            const double u[3], const IbrDualParams& p,
            double dx11[11], IbrDualRegime* reg,
            const IbrDualRegime* frz,
            const IbrDualVirtualImpedance* vi_cfg = nullptr, double gain = 0.0) {
    const cdouble V(vr, vi);
    const double id = x11[0], iq = x11[1];
    const double vdc = x11[2], th = x11[3], om = x11[4], E = x11[5];
    const double xiVd = x11[6], xiVq = x11[7], xiId = x11[8], xiIq = x11[9];
    const double k = p.kappa, wb = p.wb;
    const cdouble Vdq = V * std::polar(1.0, -th);
    const double vd = Vdq.real(), vq = Vdq.imag();
    const cdouble I = cdouble(id, iq) * std::polar(1.0, th) / k;
    const cdouble S = V * std::conj(I);
    const double Pinv = k * S.real(), Qinv = k * S.imag();
    const double dw = (k * u[0] - Pinv - p.Dv * (om - 1.0)) / p.M;
    const double dth = wb * (om - 1.0);
    const double Eref = u[2] > 0.0 ? u[2] : p.E_ref0;
    const double dE = (p.kQ * (k * u[1] - Qinv) - p.kE * (E - Eref)) / p.tauE;
    double evd = 0.0, evq = 0.0;
    if (vi_cfg) {
        gfm_voltage_error(E, id, iq, vd, vq, *vi_cfg, evd, evq);
    } else {
        const double vdref = E, vqref = 0.0;
        evd = vdref - vd;
        evq = vqref - vq;
    }
    const double idref_raw = p.kpV * evd + p.kiV * xiVd;
    double iqref_raw = p.kpV * evq + p.kiV * xiVq;
    double idref = 0.0, iqref = 0.0;
    int sat = 0;
    if (p.lvrt.enabled) {
        const double vm = std::hypot(vd, vq);
        if (vm < p.lvrt.v_on_pu) {
            const double dv = std::max(0.0, (1.0 - p.lvrt.v_deadband_pu) - vm);
            iqref_raw -= p.lvrt.k_qv * dv;
            if (p.lvrt.q_priority) {
                limit_i_q_priority(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
            } else {
                limit_i(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
            }
        } else {
            limit_i(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
        }
    } else {
        limit_i(idref_raw, iqref_raw, p.Imax, idref, iqref, sat);
    }
    const double ri_d = idref_raw - idref, ri_q = iqref_raw - iqref;
    double dh_d = conditional_hold(evd, p.kiV, ri_d, sat);
    double dh_q = conditional_hold(evq, p.kiV, ri_q, sat);
    if (frz) {
        dh_d = frz->hold_d ? 0.0 : evd;
        dh_q = frz->hold_q ? 0.0 : evq;
    }
    if (gain > 0.0) {
        dh_d -= gain * ri_d / p.kiV;
        dh_q -= gain * ri_q / p.kiV;
    }
    if (reg) {
        reg->sat = sat;
        reg->hold_d = sat && (p.kiV * evd * ri_d > 0.0);
        reg->hold_q = sat && (p.kiV * evq * ri_q > 0.0);
    }
    const double ed = idref - id, eq = iqref - iq;
    const double vcd = vd + p.Rf * id - om * p.Lf * iq + p.kpI * ed + p.kiI * xiId;
    const double vcq = vq + p.Rf * iq + om * p.Lf * id + p.kpI * eq + p.kiI * xiIq;
    const double P_ac = vcd * id + vcq * iq;
    double dcr[2];
    const int rc_dc = dc_source_rhs(vdc, x11[10], P_ac, p.dc, dcr);
    if (rc_dc != OK) return rc_dc;
    dx11[0] = (vcd - vd - p.Rf * id + om * p.Lf * iq) / (p.Lf / wb);
    dx11[1] = (vcq - vq - p.Rf * iq - om * p.Lf * id) / (p.Lf / wb);
    dx11[2] = dcr[0];
    dx11[3] = dth;
    dx11[4] = dw;
    dx11[5] = dE;
    dx11[6] = dh_d;
    dx11[7] = dh_q;
    dx11[8] = ed;
    dx11[9] = eq;
    dx11[10] = dcr[1];
    for (int j = 0; j < 11; ++j) {
        if (!std::isfinite(dx11[j])) return ERR_INTERNAL;
    }
    return OK;
}

int dual_f_impl(const double x[kIbrDualNx], double vr, double vi,
                const double u[3], IbrMode mode, int online,
                const IbrDualParams& p, double dx[kIbrDualNx],
                const IbrDualRegime* frz,
                const IbrDualVirtualImpedance* vi_cfg, double gain) {
    if (!x || !dx || !u) return ERR_INPUT;
    for (int j = 0; j < kIbrDualNx; ++j) {
        if (!std::isfinite(x[j])) return ERR_INPUT;
    }
    for (int j = 0; j < kIbrDualNx; ++j) dx[j] = 0.0;
    if (!online || mode == IbrMode::Tripped) return OK;
    if (mode == IbrMode::GFL) {
        double x11[11], d11[11];
        for (int j = 0; j < 9; ++j) x11[j] = x[j];
        x11[9] = 0.0;
        x11[10] = x[16];
        const int rc = gfl_rhs(x11, vr, vi, u, p, d11, nullptr, frz);
        if (rc != OK) return rc;
        for (int j = 0; j < 9; ++j) dx[j] = d11[j];
        dx[16] = d11[10];
    } else if (mode == IbrMode::GFM) {
        double x11[11], d11[11];
        for (int j = 0; j < 3; ++j) x11[j] = x[j];
        for (int j = 0; j < 7; ++j) x11[3 + j] = x[9 + j];
        x11[10] = x[16];
        if (gain > 0.0 && !(p.kiV > 0.0)) return ERR_INPUT;
        const int rc = gfm_rhs(x11, vr, vi, u, p, d11, nullptr, frz, vi_cfg, gain);
        if (rc != OK) return rc;
        for (int j = 0; j < 3; ++j) dx[j] = d11[j];
        for (int j = 0; j < 7; ++j) dx[9 + j] = d11[3 + j];
        dx[16] = d11[10];
    } else {
        return ERR_INPUT;
    }
    return OK;
}

int dual_regime_impl(const double x[kIbrDualNx], double vr, double vi,
                     const double u[3], IbrMode mode, int online,
                     const IbrDualParams& p, IbrDualRegime& reg,
                     const IbrDualVirtualImpedance* vi_cfg) {
    if (!x || !u) return ERR_INPUT;
    reg = IbrDualRegime{};
    if (!online || mode == IbrMode::Tripped) return OK;
    double x11[11], d11[11];
    IbrDualRegime r{};
    if (mode == IbrMode::GFL) {
        for (int j = 0; j < 9; ++j) x11[j] = x[j];
        x11[9] = 0.0;
        x11[10] = x[16];
        const int rc = gfl_rhs(x11, vr, vi, u, p, d11, &r, nullptr);
        if (rc != OK) return rc;
    } else if (mode == IbrMode::GFM) {
        for (int j = 0; j < 3; ++j) x11[j] = x[j];
        for (int j = 0; j < 7; ++j) x11[3 + j] = x[9 + j];
        x11[10] = x[16];
        const int rc = gfm_rhs(x11, vr, vi, u, p, d11, &r, nullptr, vi_cfg);
        if (rc != OK) return rc;
    } else {
        return ERR_INPUT;
    }
    reg = r;
    return OK;
}

int transfer_mode_impl(const double x[kIbrDualNx], double vr, double vi,
                       const double u[3], IbrMode source_mode, int online,
                       IbrMode target_mode, const IbrDualParams& p, double tol,
                       double xr[kIbrDualNx], IbrTransferInfo* info,
                       const IbrDualVirtualImpedance* vi_cfg) {
    if (!x || !xr || !u) return ERR_INPUT;
    if (!(tol > 0.0) || !std::isfinite(tol)) return ERR_INPUT;
    if (!std::isfinite(vr) || !std::isfinite(vi)) return ERR_INPUT;
    const cdouble V(vr, vi);
    if (std::abs(V) <= 0.0) return ERR_INPUT;
    for (int j = 0; j < kIbrDualNx; ++j) {
        if (!std::isfinite(x[j])) return ERR_INPUT;
    }
    if (!online) return ERR_INPUT;
    if (source_mode != IbrMode::GFL && source_mode != IbrMode::GFM) return ERR_INPUT;
    if (target_mode != IbrMode::GFL && target_mode != IbrMode::GFM) return ERR_INPUT;

    double ilr = 0.0, ili = 0.0;
    if (ibr_dual_current(x, source_mode, 1, p, ilr, ili) != OK) return ERR_INTERNAL;
    const cdouble Il(ilr, ili);
    const cdouble Sl = V * std::conj(Il);
    const double P = Sl.real(), Q = Sl.imag();

    double xe[kIbrDualNx];
    for (int j = 0; j < kIbrDualNx; ++j) xe[j] = x[j];
    double eq[kIbrDualNx];
    if (target_mode == IbrMode::GFM) {
        const int rc_eq = vi_cfg
            ? ibr_dual_equilibrium_gfm_vi(vr, vi, P, Q, p, eq, vi_cfg)
            : ibr_dual_equilibrium_gfm(vr, vi, P, Q, p, eq);
        if (rc_eq != OK) return ERR_INPUT;
        if (source_mode == IbrMode::GFL) {
            const cdouble Vdq = V * std::polar(1.0, -x[3]);
            const double dw = p.kpPLL * Vdq.imag() + p.kiPLL * x[4];
            eq[10] = 1.0 + dw / p.wb;
        }
        for (int j = 0; j < 3; ++j) xe[j] = eq[j];
        for (int j = 0; j < 7; ++j) xe[9 + j] = eq[9 + j];
        xe[16] = eq[16];
    } else {
        if (ibr_dual_equilibrium_gfl(vr, vi, P, Q, p, eq) != OK) return ERR_INPUT;
        if (source_mode == IbrMode::GFM && p.kiPLL > 0.0) {
            eq[4] = p.wb * (x[10] - 1.0) / p.kiPLL;
        }
        for (int j = 0; j < 9; ++j) xe[j] = eq[j];
        xe[16] = eq[16];
    }
    xe[2] = x[2];
    xe[16] = x[16];

    if (vi_cfg) {
        for (int j = 0; j < kIbrDualNx; ++j) {
            if (!std::isfinite(xe[j])) return ERR_INPUT;
        }
    }

    double irr = 0.0, iri = 0.0;
    if (ibr_dual_current(xe, target_mode, 1, p, irr, iri) != OK) return ERR_INTERNAL;
    const cdouble Ir(irr, iri);
    const cdouble Sr = V * std::conj(Ir);
    const double jump = std::abs(Ir - Il);

    if (info) {
        info->Vr = vr;
        info->Vi = vi;
        info->Il_r = ilr;
        info->Il_i = ili;
        info->Ir_r = irr;
        info->Ir_i = iri;
        info->P_left = P;
        info->Q_left = Q;
        info->P_right = Sr.real();
        info->Q_right = Sr.imag();
        info->Vdc_left = x[2];
        info->Vdc_right = xe[2];
        info->Idc_left = x[16];
        info->Idc_right = xe[16];
        info->tol = tol;
        info->jump = jump;
        info->source_mode = static_cast<int>(source_mode);
        info->target_mode = static_cast<int>(target_mode);
    }
    if (!(jump <= tol)) return ERR_CONTINUITY;
    for (int j = 0; j < kIbrDualNx; ++j) xr[j] = xe[j];
    return OK;
}

} // namespace

void ibr_dual_fill_default_params(double rating_mva, double system_base_mva,
                                  double v_mag_pu, double p_sys_pu, double q_sys_pu,
                                  IbrDualParams& out) {
    constexpr double kHsys = 1.20;
    constexpr double kDroop = 0.05;
    out = IbrDualParams{};
    out.Lf = 0.15;
    out.Rf = 0.015;
    out.Cdc = 0.10;
    out.Vdc_ref = 1.0;
    out.Imax = 1.2;
    out.kpPLL = 1.2;
    out.kiPLL = 5.0;
    out.kpP = 0.8;
    out.kiP = 2.5;
    out.kpQ = 0.8;
    out.kiQ = 2.5;
    out.kpI = 0.3;
    out.kiI = 4.0;
    out.M = 2.0 * kHsys * system_base_mva / rating_mva;
    if (!(out.M > 0.0)) out.M = 1e-6;
    out.Dv = 1.0 / kDroop;
    out.tauE = 0.05;
    out.kQ = 0.25;
    out.kE = 8.0;
    out.kpV = 1.2;
    out.kiV = 4.5;
    out.kappa = system_base_mva / rating_mva;
    out.wb = kTwoPi60;
    out.E_ref0 = v_mag_pu;

    const double Vdc0 = 1.0;
    const double Pr = 1.0;
    const double eps_dc = 0.10;
    const double delta_ch = 0.02;
    const double Rdc = eps_dc * Vdc0 * Vdc0 / Pr;
    const double id0 = out.kappa * p_sys_pu / v_mag_pu;
    const double iq0 = -out.kappa * q_sys_pu / v_mag_pu;
    const double Pac0 = out.kappa * p_sys_pu + out.Rf * (id0 * id0 + iq0 * iq0);
    out.dc.Rdc = Rdc;
    out.dc.Edc = Vdc0 + Rdc * Pac0 / Vdc0;
    out.dc.Cdc = 0.10;
    out.dc.Vdc_max = 1.10;
    out.dc.Rch = 1.10 * 1.10 * delta_ch * (1.0 + delta_ch) / Pr;
    out.dc.tau_s = 0.005;
    out.dc.Pmax = 1.272;
    out.dc.eps_dc = eps_dc;
}

int ibr_dual_f(const double x[kIbrDualNx], double vr, double vi, const double u[3],
               IbrMode mode, int online, const IbrDualParams& p,
               double dx[kIbrDualNx], const IbrDualRegime* frz) {
    return dual_f_impl(x, vr, vi, u, mode, online, p, dx, frz, nullptr, 0.0);
}

int ibr_dual_f_aw(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                  IbrMode mode, int online, const IbrDualParams& p,
                  double dx[kIbrDualNx], const IbrDualRegime* frz, double gain) {
    if (!std::isfinite(gain) || gain < 0.0) return ERR_INPUT;
    const int rc = ibr_dual_f(x, vr, vi, u, mode, online, p, dx, frz);
    if (rc != OK || gain == 0.0 || !online || mode != IbrMode::GFM) return rc;
    if (!(p.kiV > 0.0)) return ERR_INPUT;
    const cdouble vdq = cdouble(vr, vi) * std::polar(1.0, -x[9]);
    const double raw_d = p.kpV * (x[11] - vdq.real()) + p.kiV * x[12];
    const double raw_q = -p.kpV * vdq.imag() + p.kiV * x[13];
    double limited_d = 0.0, limited_q = 0.0;
    int saturated = 0;
    limit_i(raw_d, raw_q, p.Imax, limited_d, limited_q, saturated);
    dx[12] -= gain * (raw_d - limited_d) / p.kiV;
    dx[13] -= gain * (raw_q - limited_q) / p.kiV;
    return (std::isfinite(dx[12]) && std::isfinite(dx[13])) ? OK : ERR_INTERNAL;
}

int ibr_dual_f_vi(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                  IbrMode mode, int online, const IbrDualParams& p,
                  double dx[kIbrDualNx], const IbrDualRegime* frz, double gain,
                  const IbrDualVirtualImpedance* vi_cfg) {
    if (!valid_vi(vi_cfg)) return ERR_INPUT;
    if (!active_vi(vi_cfg)) {
        return ibr_dual_f_aw(x, vr, vi, u, mode, online, p, dx, frz, gain);
    }
    if (!valid_vi_kappa(p)) return ERR_INPUT;
    if (!std::isfinite(gain) || gain < 0.0) return ERR_INPUT;
    return dual_f_impl(x, vr, vi, u, mode, online, p, dx, frz, vi_cfg, gain);
}

int ibr_dual_current(const double x[kIbrDualNx], IbrMode mode, int online,
                     const IbrDualParams& p, double& ir_out, double& ii_out) {
    if (!x) return ERR_INPUT;
    if (!online || mode == IbrMode::Tripped) {
        ir_out = 0.0;
        ii_out = 0.0;
        return OK;
    }
    const double th = (mode == IbrMode::GFL) ? x[3] : x[9];
    const cdouble I = cdouble(x[0], x[1]) * std::polar(1.0, th) / p.kappa;
    ir_out = I.real();
    ii_out = I.imag();
    return OK;
}

int ibr_dual_regime(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                    IbrMode mode, int online, const IbrDualParams& p,
                    IbrDualRegime& reg_out) {
    return dual_regime_impl(x, vr, vi, u, mode, online, p, reg_out, nullptr);
}

int ibr_dual_regime_vi(const double x[kIbrDualNx], double vr, double vi, const double u[3],
                       IbrMode mode, int online, const IbrDualParams& p,
                       IbrDualRegime& reg_out,
                       const IbrDualVirtualImpedance* vi_cfg) {
    if (!valid_vi(vi_cfg)) return ERR_INPUT;
    if (!active_vi(vi_cfg)) {
        return ibr_dual_regime(x, vr, vi, u, mode, online, p, reg_out);
    }
    if (!valid_vi_kappa(p)) return ERR_INPUT;
    return dual_regime_impl(x, vr, vi, u, mode, online, p, reg_out, vi_cfg);
}

int ibr_dual_equilibrium_gfl(double vr, double vi, double p_sys_pu, double q_sys_pu,
                               const IbrDualParams& p, double x_out[kIbrDualNx]) {
    if (!x_out) return ERR_INPUT;
    const cdouble V(vr, vi);
    if (!std::isfinite(vr) || !std::isfinite(vi) || std::abs(V) <= 0.0) return ERR_INPUT;
    const double Vm = std::abs(V), th = std::arg(V), k = p.kappa;
    const double id = k * p_sys_pu / Vm, iq = -k * q_sys_pu / Vm;
    double dc0[2];
    const double Pac = k * p_sys_pu + p.Rf * (id * id + iq * iq);
    if (dc_source_equilibrium_fixed(Pac, p.dc, dc0) != OK) return ERR_INPUT;
    x_out[0] = id;
    x_out[1] = iq;
    x_out[2] = dc0[0];
    x_out[3] = th;
    x_out[4] = 0.0;
    x_out[5] = id / p.kiP;
    x_out[6] = -iq / p.kiQ;
    x_out[7] = 0.0;
    x_out[8] = 0.0;
    x_out[9] = 0.0;
    x_out[10] = 0.0;
    x_out[11] = 0.0;
    x_out[12] = 0.0;
    x_out[13] = 0.0;
    x_out[14] = 0.0;
    x_out[15] = 0.0;
    x_out[16] = dc0[1];
    return OK;
}

int ibr_dual_equilibrium_gfm(double vr, double vi, double p_sys_pu, double q_sys_pu,
                               const IbrDualParams& p, double x_out[kIbrDualNx]) {
    if (!x_out) return ERR_INPUT;
    const cdouble V(vr, vi);
    if (!std::isfinite(vr) || !std::isfinite(vi) || std::abs(V) <= 0.0) return ERR_INPUT;
    const double Vm = std::abs(V), th = std::arg(V), k = p.kappa;
    const cdouble I_sys = std::conj(cdouble(p_sys_pu, q_sys_pu) / V);
    const cdouble I_inv = k * I_sys;
    const cdouble Idq = I_inv * std::polar(1.0, -th);
    const double id = Idq.real(), iq = Idq.imag();
    double dc0[2];
    const double Pac = k * p_sys_pu + p.Rf * (id * id + iq * iq);
    if (dc_source_equilibrium_fixed(Pac, p.dc, dc0) != OK) return ERR_INPUT;
    x_out[0] = id;
    x_out[1] = iq;
    x_out[2] = dc0[0];
    x_out[3] = 0.0;
    x_out[4] = 0.0;
    x_out[5] = 0.0;
    x_out[6] = 0.0;
    x_out[7] = 0.0;
    x_out[8] = 0.0;
    x_out[9] = th;
    x_out[10] = 1.0;
    x_out[11] = Vm;
    x_out[12] = id / p.kiV;
    x_out[13] = iq / p.kiV;
    x_out[14] = 0.0;
    x_out[15] = 0.0;
    x_out[16] = dc0[1];
    return OK;
}

int ibr_dual_equilibrium_gfm_vi(double vr, double vi, double p_sys_pu, double q_sys_pu,
                                  const IbrDualParams& p, double x_out[kIbrDualNx],
                                  const IbrDualVirtualImpedance* vi_cfg) {
    if (!valid_vi(vi_cfg)) return ERR_INPUT;
    if (!active_vi(vi_cfg)) {
        return ibr_dual_equilibrium_gfm(vr, vi, p_sys_pu, q_sys_pu, p, x_out);
    }
    if (!valid_vi_kappa(p) || !x_out) return ERR_INPUT;
    if (!std::isfinite(p.kiV) || !(p.kiV > 0.0)) return ERR_INPUT;
    const cdouble V(vr, vi);
    if (!std::isfinite(vr) || !std::isfinite(vi) || std::abs(V) <= 0.0) return ERR_INPUT;
    if (!std::isfinite(p_sys_pu) || !std::isfinite(q_sys_pu)) return ERR_INPUT;
    const double k = p.kappa;
    const cdouble I_inv = k * std::conj(cdouble(p_sys_pu, q_sys_pu) / V);
    const cdouble Edev = V + cdouble(vi_cfg->Rv, vi_cfg->Xv) * I_inv;
    const double Em = std::abs(Edev);
    if (!std::isfinite(Edev.real()) || !std::isfinite(Edev.imag()) ||
        !std::isfinite(Em) || !(Em > 0.0)) {
        return ERR_INPUT;
    }
    const double th = std::arg(Edev);
    const cdouble Idq = I_inv * std::polar(1.0, -th);
    const double id = Idq.real(), iq = Idq.imag();
    double dc0[2];
    const double Pac = k * p_sys_pu + p.Rf * (id * id + iq * iq);
    if (dc_source_equilibrium_fixed(Pac, p.dc, dc0) != OK) return ERR_INPUT;
    const double seed[kIbrDualNx] = {
        id, iq, dc0[0], 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
        th, 1.0, Em, id / p.kiV, iq / p.kiV, 0.0, 0.0, dc0[1]
    };
    for (int j = 0; j < kIbrDualNx; ++j) {
        if (!std::isfinite(seed[j])) return ERR_INPUT;
    }
    for (int j = 0; j < kIbrDualNx; ++j) x_out[j] = seed[j];
    return OK;
}

int ibr_dual_transfer_mode(const double x[kIbrDualNx], double vr, double vi,
                           const double u[3], IbrMode source_mode, int online,
                           IbrMode target_mode, const IbrDualParams& p, double tol,
                           double xr_out[kIbrDualNx], IbrTransferInfo* info_out) {
    return transfer_mode_impl(x, vr, vi, u, source_mode, online, target_mode,
                              p, tol, xr_out, info_out, nullptr);
}

int ibr_dual_transfer_mode_vi(const double x[kIbrDualNx], double vr, double vi,
                              const double u[3], IbrMode source_mode, int online,
                              IbrMode target_mode, const IbrDualParams& p, double tol,
                              double xr_out[kIbrDualNx], IbrTransferInfo* info_out,
                              const IbrDualVirtualImpedance* vi_cfg) {
    if (!valid_vi(vi_cfg)) return ERR_INPUT;
    if (!active_vi(vi_cfg)) {
        return ibr_dual_transfer_mode(x, vr, vi, u, source_mode, online,
                                      target_mode, p, tol, xr_out, info_out);
    }
    if (!valid_vi_kappa(p)) return ERR_INPUT;
    return transfer_mode_impl(x, vr, vi, u, source_mode, online, target_mode,
                              p, tol, xr_out, info_out, vi_cfg);
}

double ibr_dual_omega_pu(const double x[kIbrDualNx], double vr, double vi,
                         IbrMode mode, const IbrDualParams& p) {
    if (!x) return 1.0;
    if (mode == IbrMode::GFL) {
        const cdouble vdq = cdouble(vr, vi) * std::polar(1.0, -x[3]);
        const double dw = p.kpPLL * vdq.imag() + p.kiPLL * x[4];
        return 1.0 + dw / p.wb;
    }
    return x[10];
}

IbrDualDevice::IbrDualDevice(std::string id, int bus_ext, int bus_idx,
                             double rating_mva, IbrDualParams params,
                             IbrDualVirtualImpedance vi)
    : id_(std::move(id)),
      bus_ext_(bus_ext),
      bus_idx_(bus_idx),
      rating_mva_(rating_mva),
      params_(params),
      vi_(vi) {}

Status IbrDualDevice::init_equilibrium(TerminalPhasor v0, double p_sys_pu, double q_sys_pu,
                                       IbrMode initial_mode, double* x_out, double* u_out) const {
    if (!x_out || !u_out) return ERR_INPUT;
    int rc = ERR_INPUT;
    if (initial_mode == IbrMode::GFL) {
        rc = ibr_dual_equilibrium_gfl(v0.vr, v0.vi, p_sys_pu, q_sys_pu, params_, x_out);
        u_out[2] = params_.E_ref0;
    } else if (initial_mode == IbrMode::GFM) {
        rc = ibr_dual_equilibrium_gfm_vi(v0.vr, v0.vi, p_sys_pu, q_sys_pu, params_, x_out, &vi_);
        u_out[2] = (rc == OK) ? x_out[11] : params_.E_ref0;
    } else {
        return ERR_INPUT;
    }
    if (rc != OK) return static_cast<Status>(rc);
    u_out[0] = p_sys_pu;
    u_out[1] = q_sys_pu;
    return OK;
}

Status IbrDualDevice::eval_rhs(const double* x, TerminalPhasor v, const DeviceRuntimeView& rt,
                               bool freeze_limiters, double* dx_out) const {
    if (!rt.u_ref || rt.n_u < 3) return ERR_INPUT;
    const IbrDualRegime* frz = freeze_limiters ? &rt.regime : nullptr;
    const int rc = ibr_dual_f_vi(x, v.vr, v.vi, rt.u_ref, rt.mode, rt.online,
                                 params_, dx_out, frz, rt.gfm_aw_gain, &vi_);
    return static_cast<Status>(rc);
}

Status IbrDualDevice::eval_network_current(const double* x, TerminalPhasor /*v*/,
                                           const DeviceRuntimeView& rt,
                                           CurrentPhasor& i_out) const {
    const int rc = ibr_dual_current(x, rt.mode, rt.online, params_, i_out.ir, i_out.ii);
    return static_cast<Status>(rc);
}

Status IbrDualDevice::update_limiter_regime(const double* x, TerminalPhasor v,
                                            const double* u_ref, IbrMode mode, int online,
                                            IbrDualRegime& regime_out) const {
    const int rc = ibr_dual_regime_vi(x, v.vr, v.vi, u_ref, mode, online, params_,
                                      regime_out, &vi_);
    return static_cast<Status>(rc);
}

Status IbrDualDevice::transfer_mode(const double* x_left, TerminalPhasor v,
                                    const double* u_ref, IbrMode source_mode, int online,
                                    IbrMode target_mode, double tol,
                                    double* x_right_out, IbrTransferInfo* info_out) const {
    const int rc = ibr_dual_transfer_mode_vi(x_left, v.vr, v.vi, u_ref, source_mode, online,
                                             target_mode, params_, tol, x_right_out,
                                             info_out, &vi_);
    return static_cast<Status>(rc);
}

} // namespace gfl::dev
