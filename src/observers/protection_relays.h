#ifndef GFL_HYBRID_OBSERVERS_PROTECTION_RELAYS_H
#define GFL_HYBRID_OBSERVERS_PROTECTION_RELAYS_H

#include "gfl_hybrid/config.h"
#include "devices/device_registry.h"
#include "network/network_model.h"

#include <functional>
#include <string>
#include <vector>

namespace gfl::obs {

struct ProtTripRecord {
    double t_s = 0.0;
    int kind = 0; // 1=UV_SG, 2=OC_branch, 3=OC_isolate, 4=zone_iso, 5=US_SG, 6=OS_SG
    int target_index = -1;
    double value = 0.0;
};

struct ProtectionState {
    std::vector<double> uv_since;
    std::vector<double> us_since;
    std::vector<double> os_since;
    std::vector<double> oc_since;
    double flt_iso_since = -1.0;
    bool flt_iso_done = false;
    std::vector<ProtTripRecord> trips;

    void init(int n_sg, int n_branches);
};

// Evaluates load-stranding check over a candidate branch_open mask (1 = open).
bool strands_load_check(const net::NetworkModel& net,
                        const std::vector<char>& branch_open_mask,
                        const std::vector<int>& sg_online,
                        const std::vector<int>& ibr_online,
                        const std::vector<int>& sg_bus_idx,
                        const std::vector<int>& ibr_bus_idx);

struct ProtectionStepActions {
    struct SgTrip {
        int sg_index = -1;
        std::string reason;
    };
    std::vector<SgTrip> sg_trips;
    bool topology_changed = false;
};

// Runs measured relays (R1 UV, R4 US/OS, R3 zone isolation, R2 OC) on accepted step state.
void evaluate_protection_relays(double t_now,
                                const ProtectionConfig& cfg,
                                const net::NetworkModel& net,
                                const dev::DeviceRuntimeAllocation& alloc,
                                const std::vector<double>& xs,
                                const std::vector<double>& ys,
                                const std::vector<int>& sg_online,
                                const std::vector<int>& ibr_online,
                                bool fault_active,
                                int fault_bus_idx,
                                std::vector<char>& br_open_inout,
                                int& n_branch_open_inout,
                                ProtectionState& state,
                                ProtectionStepActions& actions_out);

} // namespace gfl::obs

#endif // GFL_HYBRID_OBSERVERS_PROTECTION_RELAYS_H
