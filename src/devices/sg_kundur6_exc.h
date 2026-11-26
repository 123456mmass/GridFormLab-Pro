#ifndef GFL_HYBRID_DEVICES_SG_KUNDUR6_EXC_H
#define GFL_HYBRID_DEVICES_SG_KUNDUR6_EXC_H

#include "devices/sg_kundur6_gov.h"

#include <string>

namespace gfl::dev {

struct SgExcitationDef {
    std::string device_id;
    int bus_ext = 0;
    double Kp_goc = 4.4;
    double Ki_goc_per_s = 1.5;
    double Ta_s = 0.05;
    double Tt_s = 0.05;
    double Emin_pu = 0.0;
    double Emax_factor = 2.0;
    double rate_factor_per_s = 1.0;
    bool enabled = false;
};

struct SgExcitationParams {
    double Kp = 0.0, Ki = 0.0, Ta = 0.05, Tt = 0.05;
    double Emin = 0.0, Emax = 10.0, R = 5.0;
    double Efd0 = 1.0, Vref = 1.0, kv = 1.0, g_oc = 1.0;
};

struct SgExcitationObs {
    double reference = 0.0, measured = 0.0, error = 0.0;
    double raw = 0.0, limited = 0.0, realized = 0.0;
    double d_eta = 0.0, d_efd = 0.0;
    int amplitude_limited = 0, rate_limited = 0;
};

bool excitation_init(const SgExcitationDef& def, const SgKundur6PlantParams& plant,
                     double Vr, double Vi, double Efd0,
                     SgExcitationParams& out, double x[2], std::string& error);

bool excitation_eval(const SgExcitationParams& p, const double x[2],
                     const double sg_x[11], double Vr, double Vi,
                     int online, SgExcitationObs& out, double v_pss = 0.0);

bool excitation_accepted(const SgExcitationParams& p, const double x[2], double tol = 1e-8);

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_SG_KUNDUR6_EXC_H
