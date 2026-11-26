#include "devices/sg_kundur6_pss.h"

#include <algorithm>
#include <cmath>

namespace gfl::dev {

namespace {
inline bool pos_fin(double v) { return std::isfinite(v) && v > 0.0; }
} // namespace

bool pss_init(const SgPssDef& def, double x0[kSgPssNx], std::string& error) {
    error.clear();
    if (!x0) {
        error = "PSS state output null";
        return false;
    }
    if (!std::isfinite(def.K_pss) || def.K_pss < 0.0 ||
        !pos_fin(def.Tw_s) || !std::isfinite(def.T1_s) || def.T1_s < 0.0 ||
        !pos_fin(def.T2_s) || !std::isfinite(def.T3_s) || def.T3_s < 0.0 ||
        !pos_fin(def.T4_s) || !std::isfinite(def.Vs_min) || !std::isfinite(def.Vs_max) ||
        def.Vs_max <= def.Vs_min) {
        error = "Invalid IEEE PSS1A parameters";
        return false;
    }
    x0[0] = 0.0;
    x0[1] = 0.0;
    x0[2] = 0.0;
    return true;
}

bool pss_eval(const SgPssDef& p, const double x[kSgPssNx],
              double omega_pu, int online, SgPssObs& out) {
    if (!x || !std::isfinite(omega_pu)) return false;
    for (int i = 0; i < kSgPssNx; ++i) {
        if (!std::isfinite(x[i])) return false;
    }
    out = SgPssObs{};
    if (!online) {
        // Decay PSS states gently back to zero while offline
        out.dx[0] = -x[0] / p.Tw_s;
        out.dx[1] = -x[1] / p.T2_s;
        out.dx[2] = -x[2] / p.T4_s;
        out.v_pss = 0.0;
        return true;
    }
    const double dw = omega_pu - 1.0;
    // Washout: Y_w = K_pss * dw - x_w, dx_w = Y_w / Tw
    const double yw = p.K_pss * dw - x[0];
    const double dxw = yw / p.Tw_s;

    // Lead-lag stage 1: (1 + s*T1)/(1 + s*T2)
    const double r1 = p.T1_s / p.T2_s;
    const double y1 = r1 * yw + x[1];
    const double dx1 = ((1.0 - r1) * yw - x[1]) / p.T2_s;

    // Lead-lag stage 2: (1 + s*T3)/(1 + s*T4)
    const double r2 = p.T3_s / p.T4_s;
    const double y2 = r2 * y1 + x[2];
    const double dx2 = ((1.0 - r2) * y1 - x[2]) / p.T4_s;

    out.dx[0] = dxw;
    out.dx[1] = dx1;
    out.dx[2] = dx2;
    out.v_pss = std::min(std::max(y2, p.Vs_min), p.Vs_max);
    return std::isfinite(out.v_pss) && std::isfinite(dxw) && std::isfinite(dx1) && std::isfinite(dx2);
}

} // namespace gfl::dev
