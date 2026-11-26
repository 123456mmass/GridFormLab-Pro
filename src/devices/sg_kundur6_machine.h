#ifndef GFL_HYBRID_DEVICES_SG_KUNDUR6_MACHINE_H
#define GFL_HYBRID_DEVICES_SG_KUNDUR6_MACHINE_H

#include "gfl_hybrid/types.h"

namespace gfl::dev {

constexpr int SG_KUNDUR6_MACHINE_NX = 6;

// 6th-order subtransient EMF synchronous machine (Kundur Section 13.3.2).
// State x[0..5] = [delta, omega, Eqp, Edp, Eqpp, Edpp] on machine base.
struct SgKundur6MachineParams {
    double Mbase_MVA = 100.0, Vbase_kV = 230.0, fbase_Hz = 60.0;
    double H = 5.0, D = 0.0, Ra = 0.0, Xl = 0.0;
    double Lad = 1.0, Lfd = 0.1, L1d = 0.1, Rfd = 0.001, R1d = 0.01;
    double Laq = 1.0, L1q = 0.1, L2q = 0.1, R1q = 0.01, R2q = 0.01;
    double Ladu = 1.0;

    // Derived quantities populated by sg_kundur6_machine_derive()
    double omega_base_rad = 0.0;
    double Lad_p = 0.0, Laq_p = 0.0, Lad_pp = 0.0, Laq_pp = 0.0;
    double Xd_pp = 0.0, Xq_pp = 0.0, efd_scale = 0.0;
    double emf_from_flux[16] = {};
    double flux_from_emf[16] = {};
    double mapping_condition_inf = 0.0;
};

struct SgKundur6MachineObs {
    double delta = 0.0, omega = 1.0, Pt = 0.0, Qt = 0.0, Te = 0.0, Tm = 0.0;
    double Efd = 0.0, Ifd = 0.0, id = 0.0, iq = 0.0;
    double Ir = 0.0, Ii = 0.0;
    double Vmachine_r = 0.0, Vmachine_i = 0.0;
    double machine_phase_rate_rad_s = 0.0;
    int machine_phase_rate_valid = 0;
};

int sg_kundur6_machine_derive(SgKundur6MachineParams& p);
int sg_kundur6_machine_validate(const SgKundur6MachineParams& p);
int sg_kundur6_machine_f(const double x[6], double Vr, double Vi,
                         double Tm, double Efd, int online,
                         const SgKundur6MachineParams& p, double dx[6]);
int sg_kundur6_machine_current(const double x[6], double Vr, double Vi, int online,
                               const SgKundur6MachineParams& p, double& Ir, double& Ii);
int sg_kundur6_machine_observe(const double x[6], double Vr, double Vi,
                               double Tm, double Efd, int online,
                               const SgKundur6MachineParams& p, SgKundur6MachineObs& obs);
int sg_kundur6_machine_equilibrium(double Vr, double Vi, double P, double Q,
                                   const SgKundur6MachineParams& p,
                                   double x[6], double& Efd0, double& Tm0);

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_SG_KUNDUR6_MACHINE_H
