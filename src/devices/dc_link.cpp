#include "devices/dc_link.h"

#include <cmath>

namespace gfl::dev {

int dc_source_rhs(double vdc, double idc, double Pac, const DcSourceParams& p, double out[2]) {
    if (!out) return ERR_INPUT;
    if (!std::isfinite(vdc) || vdc <= 1e-6) return ERR_INPUT;
    if (!std::isfinite(idc) || !std::isfinite(Pac)) return ERR_INPUT;
    const double i_load = Pac / vdc;
    const double i_ch = std::fmax(0.0, vdc - p.Vdc_max) / p.Rch;
    const double dvdc = (idc - i_load - i_ch) / p.Cdc;
    const double didc = ((p.Edc - vdc) / p.Rdc - idc) / p.tau_s;
    if (!std::isfinite(dvdc) || !std::isfinite(didc)) return ERR_INTERNAL;
    out[0] = dvdc;
    out[1] = didc;
    return OK;
}

int dc_source_equilibrium_fixed(double Pac, const DcSourceParams& p, double out[2]) {
    if (!out || !std::isfinite(Pac)) return ERR_INPUT;
    const double disc = p.Edc * p.Edc - 4.0 * p.Rdc * Pac;
    if (disc <= 0.0) return ERR_INPUT;
    const double vdc = (p.Edc + std::sqrt(disc)) / 2.0;
    if (vdc > p.Vdc_max) return ERR_INPUT;
    const double idc = (p.Edc - vdc) / p.Rdc;
    if (!std::isfinite(vdc) || !std::isfinite(idc)) return ERR_INPUT;
    out[0] = vdc;
    out[1] = idc;
    return OK;
}

} // namespace gfl::dev
