#ifndef GFL_HYBRID_TYPES_H
#define GFL_HYBRID_TYPES_H

#include <cstdint>
#include <string>

#if defined(_WIN32)
#  if defined(GFL_HYBRID_EXPORTS)
#    define GFL_HYBRID_API __declspec(dllexport)
#  else
#    define GFL_HYBRID_API
#  endif
#else
#  define GFL_HYBRID_API
#endif

namespace gfl {

enum Status : int {
    OK = 0,
    ERR_INPUT = 1,
    ERR_PARITY = 2,
    ERR_SINGULAR = 3,
    ERR_INTERNAL = 4,
    ERR_CONTINUITY = 5,
    ERR_CONVERGENCE = 6,
    ERR_DOMAIN = 7
};

enum class BusType : int {
    Slack = 1,
    PV = 2,
    PQ = 3
};

enum class PfMethod : int {
    NewtonRaphson = 0,
    DampedNewton = 1,
    GaussSeidel = 2,
    FastDecoupledXB = 3,
    FastDecoupledBX = 4,
    DcPowerFlow = 5
};

enum class TsIntegrator : int {
    Trapezoidal = 0,
    TrBdf2 = 1,
    BackwardEuler = 2,
    Bdf2 = 3,
    ImplicitMidpoint = 4,
    AdaptiveTrapezoidal = 5
};

enum class IbrMode : int {
    GFL = 0,
    GFM = 1,
    Tripped = 2
};

enum class GfmFamily : int {
    Coordinated = 0,
    Independent = 1
};

enum class SgModelType : int {
    Classical = 1,
    Kundur6 = 3
};

enum class EventKind : int {
    SgTrip = 1,
    BusFault = 2,
    FaultClear = 3,
    IbrTrip = 4,
    SgClose = 5,
    BranchOpen = 6,
    BranchClose = 7,
    LoadScale = 8,
    BusLoadRestore = 9
};

struct TerminalPhasor {
    double vr = 0.0;
    double vi = 0.0;
};

struct CurrentPhasor {
    double ir = 0.0;
    double ii = 0.0;
};

struct ScheduledEvent {
    double t_s = 0.0;
    EventKind kind = EventKind::SgTrip;
    int device_index = -1;
    std::string device_id;
    int bus_ext = -1;
    int branch_index = -1; // 1-based branch row if provided
    int from_ext = -1;
    int to_ext = -1;
    double r_pu = 0.0;
    double x_pu = 0.0;
    double load_scale = 1.0;
};

inline const char* pf_method_name(PfMethod m) {
    switch (m) {
        case PfMethod::NewtonRaphson: return "newton_raphson";
        case PfMethod::DampedNewton: return "damped_newton";
        case PfMethod::GaussSeidel: return "gauss_seidel";
        case PfMethod::FastDecoupledXB: return "fast_decoupled_xb";
        case PfMethod::FastDecoupledBX: return "fast_decoupled_bx";
        case PfMethod::DcPowerFlow: return "dc_power_flow";
    }
    return "unknown";
}

inline const char* ts_integrator_name(TsIntegrator m) {
    switch (m) {
        case TsIntegrator::Trapezoidal: return "trapezoidal";
        case TsIntegrator::TrBdf2: return "trbdf2";
        case TsIntegrator::BackwardEuler: return "backward_euler";
        case TsIntegrator::Bdf2: return "bdf2";
        case TsIntegrator::ImplicitMidpoint: return "implicit_midpoint";
        case TsIntegrator::AdaptiveTrapezoidal: return "adaptive_trapezoidal";
    }
    return "unknown";
}

inline bool parse_pf_method(const std::string& s, PfMethod& out) {
    if (s == "newton_raphson" || s == "nr") { out = PfMethod::NewtonRaphson; return true; }
    if (s == "damped_newton" || s == "damped_nr") { out = PfMethod::DampedNewton; return true; }
    if (s == "gauss_seidel" || s == "gs") { out = PfMethod::GaussSeidel; return true; }
    if (s == "fast_decoupled_xb" || s == "fdlf_xb" || s == "fdlf") { out = PfMethod::FastDecoupledXB; return true; }
    if (s == "fast_decoupled_bx" || s == "fdlf_bx") { out = PfMethod::FastDecoupledBX; return true; }
    if (s == "dc_power_flow" || s == "dcpf" || s == "dc") { out = PfMethod::DcPowerFlow; return true; }
    return false;
}

inline bool parse_ts_integrator(const std::string& s, TsIntegrator& out) {
    if (s == "trapezoidal" || s == "trap") { out = TsIntegrator::Trapezoidal; return true; }
    if (s == "trbdf2" || s == "tr_bdf2") { out = TsIntegrator::TrBdf2; return true; }
    if (s == "backward_euler" || s == "be" || s == "bdf1") { out = TsIntegrator::BackwardEuler; return true; }
    if (s == "bdf2") { out = TsIntegrator::Bdf2; return true; }
    if (s == "implicit_midpoint" || s == "midpoint") { out = TsIntegrator::ImplicitMidpoint; return true; }
    if (s == "adaptive_trapezoidal" || s == "adaptive_trap") { out = TsIntegrator::AdaptiveTrapezoidal; return true; }
    return false;
}

} // namespace gfl

#endif // GFL_HYBRID_TYPES_H
