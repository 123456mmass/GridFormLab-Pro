#ifndef GFL_HYBRID_DEVICES_DC_LINK_H
#define GFL_HYBRID_DEVICES_DC_LINK_H

#include "gfl_hybrid/types.h"

namespace gfl::dev {

struct DcSourceParams {
    double Rdc = 0.10;
    double Edc = 1.05;
    double Cdc = 0.10;
    double Vdc_max = 1.10;
    double Rch = 0.024684;
    double tau_s = 0.005;
    double Pmax = 1.272;
    double eps_dc = 0.10;
};

// DC-link capacitor + Thevenin source + braking chopper ODE:
//   i_load = Pac / vdc, i_ch = max(0, vdc - Vdc_max) / Rch
//   dVdc   = (idc - i_load - i_ch) / Cdc
//   dIdc   = ((Edc - vdc) / Rdc - idc) / tau_s
int dc_source_rhs(double vdc, double idc, double Pac, const DcSourceParams& p, double out[2]);

// Fixed-plant high-branch equilibrium (supports negative Pac for power absorption):
//   disc = Edc^2 - 4*Rdc*Pac > 0
//   vdc  = (Edc + sqrt(disc)) / 2 <= Vdc_max
//   idc  = (Edc - vdc) / Rdc
int dc_source_equilibrium_fixed(double Pac, const DcSourceParams& p, double out[2]);

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_DC_LINK_H
