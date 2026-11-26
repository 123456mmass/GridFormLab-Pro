#include "devices/sg_kundur6_machine.h"

#include <algorithm>
#include <cmath>

namespace gfl::dev {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool finite_array(const double* a, int n) {
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(a[i])) return false;
    }
    return true;
}

int canonical_check(const SgKundur6MachineParams& p) {
    const double pos[] = {p.Mbase_MVA, p.Vbase_kV, p.fbase_Hz, p.H, p.Lad,
                          p.Lfd, p.L1d, p.Rfd, p.R1d, p.Laq, p.L1q, p.L2q,
                          p.R1q, p.R2q, p.Ladu};
    for (double v : pos) {
        if (!std::isfinite(v) || v <= 0.0) return ERR_INPUT;
    }
    const double nonneg[] = {p.D, p.Ra, p.Xl};
    for (double v : nonneg) {
        if (!std::isfinite(v) || v < 0.0) return ERR_INPUT;
    }
    if (std::fabs(p.Ladu - p.Lad) > 1e-12 * std::max(p.Ladu, p.Lad)) return ERR_INPUT;
    return OK;
}

void matvec4(const double* a, const double* x, double* y) {
    for (int i = 0; i < 4; ++i) {
        double acc = 0.0;
        for (int j = 0; j < 4; ++j) acc += a[4 * i + j] * x[j];
        y[i] = acc;
    }
}

double norm_inf4(const double* a) {
    double n = 0.0;
    for (int i = 0; i < 4; ++i) {
        double s = 0.0;
        for (int j = 0; j < 4; ++j) s += std::fabs(a[4 * i + j]);
        n = std::max(n, s);
    }
    return n;
}

int derive_impl(SgKundur6MachineParams& p) {
    if (canonical_check(p) != OK) return ERR_INPUT;
    p.omega_base_rad = 2.0 * kPi * p.fbase_Hz;
    p.Lad_p = 1.0 / (1.0 / p.Lad + 1.0 / p.Lfd);
    p.Laq_p = 1.0 / (1.0 / p.Laq + 1.0 / p.L1q);
    p.Lad_pp = 1.0 / (1.0 / p.Lad + 1.0 / p.Lfd + 1.0 / p.L1d);
    p.Laq_pp = 1.0 / (1.0 / p.Laq + 1.0 / p.L1q + 1.0 / p.L2q);
    p.Xd_pp = p.Xl + p.Lad_pp;
    p.Xq_pp = p.Xl + p.Laq_pp;
    p.efd_scale = p.Rfd / p.Ladu;

    std::fill(p.emf_from_flux, p.emf_from_flux + 16, 0.0);
    std::fill(p.flux_from_emf, p.flux_from_emf + 16, 0.0);
    double* c = p.emf_from_flux;
    double* ci = p.flux_from_emf;
    c[0] = p.Lad_p / p.Lfd;     c[6] = -p.Laq_p / p.L1q;
    c[8] = p.Lad_pp / p.Lfd;    c[9] = p.Lad_pp / p.L1d;
    c[14] = -p.Laq_pp / p.L1q;  c[15] = -p.Laq_pp / p.L2q;

    ci[0] = p.Lfd / p.Lad_p;
    ci[4] = -p.L1d / p.Lad_p;   ci[6] = p.L1d / p.Lad_pp;
    ci[9] = -p.L1q / p.Laq_p;
    ci[13] = p.L2q / p.Laq_p;   ci[15] = -p.L2q / p.Laq_pp;
    p.mapping_condition_inf = norm_inf4(c) * norm_inf4(ci);

    const double d[] = {p.omega_base_rad, p.Lad_p, p.Laq_p, p.Lad_pp, p.Laq_pp,
                        p.Xd_pp, p.Xq_pp, p.efd_scale, p.mapping_condition_inf};
    for (double v : d) {
        if (!std::isfinite(v) || v <= 0.0) return ERR_INPUT;
    }
    if (!finite_array(c, 16) || !finite_array(ci, 16) || p.mapping_condition_inf > 1e12)
        return ERR_INPUT;
    if (!(p.Lad_pp < p.Lad_p && p.Lad_p < p.Lad && p.Laq_pp < p.Laq_p && p.Laq_p < p.Laq))
        return ERR_INPUT;
    return OK;
}

bool equal_tol(double a, double b) {
    return std::isfinite(a) && (b == 0.0 ? a == 0.0 : std::fabs(a - b) <= 1e-12 * std::fabs(b));
}

int check_state(const double* x, double Vr, double Vi, int online) {
    if (!x || !finite_array(x, 6) || x[1] <= 0.0 ||
        !std::isfinite(Vr) || !std::isfinite(Vi) || (online != 0 && online != 1))
        return ERR_INPUT;
    return OK;
}

int stator_currents(const double* x, double Vr, double Vi, int online,
                    const SgKundur6MachineParams& p, double& id, double& iq) {
    id = iq = 0.0;
    if (!online) return OK;
    const double s = std::sin(x[0]), c = std::cos(x[0]);
    const double vd = Vr * s - Vi * c;
    const double vq = Vr * c + Vi * s;
    const double a = vd - x[5], b = vq - x[4];
    const double det = p.Ra * p.Ra + p.Xd_pp * p.Xq_pp;
    id = (-p.Ra * a - p.Xq_pp * b) / det;
    iq = (p.Xd_pp * a - p.Ra * b) / det;
    return (std::isfinite(id) && std::isfinite(iq)) ? OK : ERR_INPUT;
}

void rotor_electrical(const double* x, double id, double iq, double Efd,
                      const SgKundur6MachineParams& p, double* de, double& Ifd) {
    double psi[4];
    matvec4(p.flux_from_emf, x + 2, psi);
    const double ad = x[4] - p.Lad_pp * id;
    const double aq = -x[5] - p.Laq_pp * iq;
    Ifd = (psi[0] - ad) / p.Lfd;
    const double dp[4] = {
        p.omega_base_rad * (p.efd_scale * Efd - p.Rfd * Ifd),
        p.omega_base_rad * p.R1d * (ad - psi[1]) / p.L1d,
        p.omega_base_rad * p.R1q * (aq - psi[2]) / p.L1q,
        p.omega_base_rad * p.R2q * (aq - psi[3]) / p.L2q
    };
    matvec4(p.emf_from_flux, dp, de);
}

int eval_rhs_impl(const double* x, double Vr, double Vi, double Tm, double Efd, int online,
                  const SgKundur6MachineParams& p, double* dx, SgKundur6MachineObs* obs) {
    double id = 0.0, iq = 0.0;
    if (stator_currents(x, Vr, Vi, online, p, id, iq) != OK) return ERR_INPUT;
    const double s = std::sin(x[0]), c = std::cos(x[0]);
    const double vd = Vr * s - Vi * c;
    const double vq = Vr * c + Vi * s;
    const double pt = online ? (vd * id + vq * iq) : 0.0;
    const double qt = online ? (vq * id - vd * iq) : 0.0;
    const double te = pt + p.Ra * (id * id + iq * iq);
    double Ifd = 0.0;
    dx[0] = p.omega_base_rad * (x[1] - 1.0);
    dx[1] = (Tm - te - p.D * (x[1] - 1.0)) / (2.0 * p.H);
    rotor_electrical(x, id, iq, Efd, p, dx + 2, Ifd);
    if (!finite_array(dx, 6) || !std::isfinite(Ifd)) return ERR_INPUT;
    if (obs) {
        SgKundur6MachineObs r{};
        r.delta = x[0];
        r.omega = x[1];
        r.Pt = pt;
        r.Qt = qt;
        r.Te = te;
        r.Tm = Tm;
        r.Efd = Efd;
        r.Ifd = Ifd;
        r.id = id;
        r.iq = iq;
        r.Ir = id * s + iq * c;
        r.Ii = -id * c + iq * s;
        r.Vmachine_r = online ? Vr : (x[4] * c + x[5] * s);
        r.Vmachine_i = online ? Vi : (x[4] * s - x[5] * c);
        const double mag2 = x[4] * x[4] + x[5] * x[5];
        if (!online && std::isfinite(mag2) && mag2 > 1e-24) {
            r.machine_phase_rate_rad_s = dx[0] + (x[5] * dx[4] - x[4] * dx[5]) / mag2;
            r.machine_phase_rate_valid = std::isfinite(r.machine_phase_rate_rad_s) ? 1 : 0;
        }
        if (!std::isfinite(r.Ir) || !std::isfinite(r.Ii) ||
            !std::isfinite(r.Vmachine_r) || !std::isfinite(r.Vmachine_i) ||
            !std::isfinite(pt) || !std::isfinite(qt) || !std::isfinite(te))
            return ERR_INPUT;
        *obs = r;
    }
    return OK;
}

} // namespace

int sg_kundur6_machine_derive(SgKundur6MachineParams& p) {
    SgKundur6MachineParams q = p;
    const int rc = derive_impl(q);
    if (rc == OK) p = q;
    return rc;
}

int sg_kundur6_machine_validate(const SgKundur6MachineParams& p) {
    SgKundur6MachineParams q = p;
    if (derive_impl(q) != OK) return ERR_INPUT;
    const double a[] = {p.omega_base_rad, p.Lad_p, p.Laq_p, p.Lad_pp, p.Laq_pp,
                        p.Xd_pp, p.Xq_pp, p.efd_scale, p.mapping_condition_inf};
    const double b[] = {q.omega_base_rad, q.Lad_p, q.Laq_p, q.Lad_pp, q.Laq_pp,
                        q.Xd_pp, q.Xq_pp, q.efd_scale, q.mapping_condition_inf};
    for (int i = 0; i < 9; ++i) {
        if (!equal_tol(a[i], b[i])) return ERR_INPUT;
    }
    for (int i = 0; i < 16; ++i) {
        if (!equal_tol(p.emf_from_flux[i], q.emf_from_flux[i]) ||
            !equal_tol(p.flux_from_emf[i], q.flux_from_emf[i]))
            return ERR_INPUT;
    }
    return OK;
}

int sg_kundur6_machine_f(const double x[6], double Vr, double Vi,
                         double Tm, double Efd, int online,
                         const SgKundur6MachineParams& p, double dx[6]) {
    if (!dx || check_state(x, Vr, Vi, online) != OK ||
        !std::isfinite(Tm) || !std::isfinite(Efd) ||
        sg_kundur6_machine_validate(p) != OK)
        return ERR_INPUT;
    double r[6];
    const int rc = eval_rhs_impl(x, Vr, Vi, Tm, Efd, online, p, r, nullptr);
    if (rc == OK) std::copy(r, r + 6, dx);
    return rc;
}

int sg_kundur6_machine_current(const double x[6], double Vr, double Vi, int online,
                               const SgKundur6MachineParams& p, double& Ir, double& Ii) {
    if (check_state(x, Vr, Vi, online) != OK || sg_kundur6_machine_validate(p) != OK)
        return ERR_INPUT;
    double id = 0.0, iq = 0.0;
    if (stator_currents(x, Vr, Vi, online, p, id, iq) != OK) return ERR_INPUT;
    const double s = std::sin(x[0]), c = std::cos(x[0]);
    const double ir = id * s + iq * c;
    const double ii = -id * c + iq * s;
    if (!std::isfinite(ir) || !std::isfinite(ii)) return ERR_INPUT;
    Ir = ir;
    Ii = ii;
    return OK;
}

int sg_kundur6_machine_observe(const double x[6], double Vr, double Vi,
                               double Tm, double Efd, int online,
                               const SgKundur6MachineParams& p, SgKundur6MachineObs& obs) {
    if (check_state(x, Vr, Vi, online) != OK ||
        !std::isfinite(Tm) || !std::isfinite(Efd) ||
        sg_kundur6_machine_validate(p) != OK)
        return ERR_INPUT;
    double dx[6];
    return eval_rhs_impl(x, Vr, Vi, Tm, Efd, online, p, dx, &obs);
}

int sg_kundur6_machine_equilibrium(double Vr, double Vi, double P, double Q,
                                   const SgKundur6MachineParams& p,
                                   double x[6], double& Efd0, double& Tm0) {
    if (!x || !std::isfinite(Vr) || !std::isfinite(Vi) ||
        !std::isfinite(P) || !std::isfinite(Q) ||
        sg_kundur6_machine_validate(p) != OK)
        return ERR_INPUT;
    const double v2 = Vr * Vr + Vi * Vi;
    if (!std::isfinite(v2) || v2 <= 1e-24) return ERR_INPUT;
    const double ir = (P * Vr + Q * Vi) / v2;
    const double ii = (P * Vi - Q * Vr) / v2;
    const double Xq = p.Xl + p.Laq;
    const double Xd = p.Xl + p.Lad;
    const double er = Vr + p.Ra * ir - Xq * ii;
    const double ei = Vi + p.Ra * ii + Xq * ir;
    if (!std::isfinite(er) || !std::isfinite(ei) || std::hypot(er, ei) <= 1e-12)
        return ERR_INPUT;
    double r[6] = {std::atan2(ei, er), 1.0, 0.0, 0.0, 0.0, 0.0};
    const double s = std::sin(r[0]), c = std::cos(r[0]);
    const double id = ir * s - ii * c;
    const double iq = ir * c + ii * s;
    const double vq = Vr * c + Vi * s;
    const double field = (vq + p.Ra * iq + Xd * id) / p.Lad;
    const double ad = p.Lad * (-id + field);
    const double aq = -p.Laq * iq;
    const double psi[4] = {ad + p.Lfd * field, ad, aq, aq};
    matvec4(p.emf_from_flux, psi, r + 2);
    const double ef = p.Ladu * field;
    const double tm = P + p.Ra * (ir * ir + ii * ii);
    double dx[6];
    SgKundur6MachineObs o;
    if (!finite_array(r, 6) || !std::isfinite(ef) || !std::isfinite(tm) ||
        eval_rhs_impl(r, Vr, Vi, tm, ef, 1, p, dx, &o) != OK)
        return ERR_INPUT;
    double residual = 0.0;
    for (double v : dx) residual = std::max(residual, std::fabs(v));
    if (residual > 1e-9 || std::fabs(o.Pt - P) > 1e-9 || std::fabs(o.Qt - Q) > 1e-9 ||
        std::fabs(o.Ir - ir) > 1e-9 || std::fabs(o.Ii - ii) > 1e-9)
        return ERR_INPUT;
    std::copy(r, r + 6, x);
    Efd0 = ef;
    Tm0 = tm;
    return OK;
}

} // namespace gfl::dev
