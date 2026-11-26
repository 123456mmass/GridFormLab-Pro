#ifndef GFL_HYBRID_DEVICES_DEVICE_REGISTRY_H
#define GFL_HYBRID_DEVICES_DEVICE_REGISTRY_H

#include "gfl_hybrid/device_interface.h"
#include "devices/ibr_dual.h"
#include "devices/sg_classical.h"
#include "devices/sg_kundur6_exc.h"
#include "devices/sg_kundur6_gov.h"
#include "devices/sg_kundur6_pss.h"
#include "network/network_model.h"
#include "network/power_flow.h"

#include <memory>
#include <string>
#include <vector>

namespace gfl::dev {

enum class IbrRatingRule : int {
    Explicit = 0,
    Round10_125Pct = 1,
    DesignN1 = 2,
    UniformTotal = 3
};

enum class PostTripRule : int {
    None = 0,
    Explicit = 1,
    RatingProportional = 2,
    PmaxProportional = 3,
    ExplicitWeight = 4
};

struct IbrParamOverrides {
    bool has_Lf = false, has_Rf = false, has_Cdc = false, has_Vdc_ref = false, has_Imax = false;
    bool has_kpPLL = false, has_kiPLL = false, has_kpP = false, has_kiP = false;
    bool has_kpQ = false, has_kiQ = false, has_kpI = false, has_kiI = false;
    bool has_M = false, has_Dv = false, has_tauE = false, has_kQ = false, has_kE = false;
    bool has_kpV = false, has_kiV = false;
    bool has_dc_Rdc = false, has_dc_Edc = false, has_dc_Cdc = false;
    bool has_dc_Vdc_max = false, has_dc_Rch = false, has_dc_tau_s = false, has_dc_Pmax = false;
    bool has_lvrt = false;
    IbrDualParams values;
};

struct IbrDeviceSpec {
    std::string id;
    int bus_ext = 0;
    IbrMode initial_mode = IbrMode::GFL;
    int initial_online = 1;

    IbrRatingRule rating_rule = IbrRatingRule::Explicit;
    double rating_mva = 100.0;
    double design_peak_factor = 1.20;
    double design_loss_margin = 0.05;
    double design_seed_target = 0.85;
    bool design_uniform_spread = false;

    IbrDualVirtualImpedance vi;
    IbrParamOverrides param_overrides;

    bool has_explicit_pq = false;
    double p_sched_sys_pu = 0.0;
    double q_sched_sys_pu = 0.0;

    PostTripRule post_trip_rule = PostTripRule::None;
    bool post_trip_inc = true;
    bool post_trip_reallocate_q = false;
    double post_trip_weight = 0.0;
    double post_trip_pmax_mw = 0.0; // used by PmaxProportional if explicit
    double u_post_trip[3] = {0.0, 0.0, 0.0};
};

struct SgDeviceSpec {
    std::string id;
    SgModelType model = SgModelType::Kundur6;
    int bus_ext = 0;
    int initial_online = 1;

    SgClassicalParams classical;
    SgKundur6PlantParams kundur6;
    SgExcitationDef excitation;
    SgPssDef pss;

    bool has_explicit_pq = false;
    double dispatch_p_sys_pu = 0.0;
    double dispatch_q_sys_pu = 0.0;
};

struct CaseDevices {
    int schema_version = 1;
    double system_base_mva = 100.0;
    double f_base_hz = 60.0;
    double uniform_total_ibr_mva = 0.0;

    bool excitation_enabled = false;
    std::string excitation_mode = "fixed";
    bool pss_enabled = false;

    std::vector<SgDeviceSpec> sgs;
    std::vector<IbrDeviceSpec> ibrs;
};

struct MaterializedSg {
    SgDeviceSpec spec;
    int bus_idx = -1;
    int state_offset = 0;
    int nx = 0;
    int exc_state_offset = -1;
    bool exc_active = false;
    SgExcitationParams exc_params;
    double exc_x0[2] = {0.0, 0.0};
    int pss_state_offset = -1;
    bool pss_active = false;
    SgPssDef pss_params;
    double pss_x0[kSgPssNx] = {0.0, 0.0, 0.0};
    double x0[SG_KUNDUR6_PLANT_NX] = {};
    double u0[3] = {0.0, 0.0, 0.0};
    double p0_sys_pu = 0.0;
    double q0_sys_pu = 0.0;
    std::unique_ptr<IDevice> device;
};

struct MaterializedIbr {
    IbrDeviceSpec spec;
    int bus_idx = -1;
    int state_offset = 0;
    int nx = kIbrDualNx;
    double resolved_rating_mva = 100.0;
    IbrDualParams resolved_params;
    double x0[kIbrDualNx] = {};
    double u0[3] = {0.0, 0.0, 0.0};
    double u_post_trip[3] = {0.0, 0.0, 0.0};
    bool has_u_post_trip = false;
    bool post_trip_inc = true;
    double p0_sys_pu = 0.0;
    double q0_sys_pu = 0.0;
    std::unique_ptr<IbrDualDevice> device;
};

// Deterministic state vector layout matching legacy equilibrium & Jacobian coloring:
//   [ SG states | IBR states | EXC states (if enabled) | V_r, V_i per bus ]
struct DeviceRuntimeAllocation {
    double system_base_mva = 100.0;
    int n_bus = 0;
    int n_sg = 0;
    int n_ibr = 0;
    int nx_sg = 0;
    int nx_ibr = 0;
    int nx_exc = 0;
    int nx_pss = 0;
    int nx_dyn = 0;
    int v_offset = 0;
    int ny_total = 0;
    bool excitation_enabled = false;
    bool pss_enabled = false;

    std::vector<MaterializedSg> sgs;
    std::vector<MaterializedIbr> ibrs;
    std::vector<double> y0; // full equilibrium state vector [nx_dyn + 2 * n_bus]
};

bool load_devices_from_json_string(const std::string& json_text,
                                   const std::string& base_dir,
                                   CaseDevices& out,
                                   std::string& err_out);

bool load_devices_from_json_file(const std::string& path,
                                 CaseDevices& out,
                                 std::string& err_out);

bool materialize_device_allocation(const net::NetworkModel& net,
                                   const net::PfResult& pf,
                                   const CaseDevices& case_devices,
                                   DeviceRuntimeAllocation& out,
                                   std::string& err_out);

} // namespace gfl::dev

#endif // GFL_HYBRID_DEVICES_DEVICE_REGISTRY_H
