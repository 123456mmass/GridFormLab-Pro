#ifndef GFL_HYBRID_DEVICES_SG_KUNDUR6_PSS_H
#define GFL_HYBRID_DEVICES_SG_KUNDUR6_PSS_H

#include <string>

namespace gfl::dev {

constexpr int kSgPssNx = 3;

// IEEE PSS1A optional 3-state speed-input stabilizer:
//   x[0] = washout state (s*Tw / (1 + s*Tw))
//   x[1] = lead-lag stage 1 state ((1 + s*T1) / (1 + s*T2))
//   x[2] = lead-lag stage 2 state ((1 + s*T3) / (1 + s*T4))
struct SgPssDef {
    bool enabled = false;
    double K_pss = 10.0;
    double Tw_s = 10.0;
    double T1_s = 0.05;
    double T2_s = 0.02;
    double T3_s = 3.0;
    double T4_s = 5.4;
    double Vs_min = -0.10;
    double Vs_max = 0.10;
};

struct SgPssObs {
    double v_pss = 0.0;
    double dx[kSgPssNx] = {0.0, 0.0, 0.0};
};

bool pss_init(const SgPssDef& def, double x0[kSgPssNx], std::string& error);

bool pss_eval(const SgPssDef& p, const double x[kSgPssNx],
              double omega_pu, int online, SgPssObs& out);

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_SG_KUNDUR6_PSS_H
