#ifndef GFL_HYBRID_ANALYSIS_PORT_SPLITTER_H
#define GFL_HYBRID_ANALYSIS_PORT_SPLITTER_H

#include "devices/device_registry.h"
#include "network/network_model.h"
#include "network/power_flow.h"

#include <string>
#include <vector>

namespace gfl::analysis {

struct PortSplitSummary {
    double rho_gfm = 0.0;
    int n_ports = 0;
    int n_devices_out = 0;
    std::vector<int> gfm_indices;
    std::vector<int> gfl_indices;
    std::vector<int> port_of_device;
};

// Splits each original IBR port into fixed GFM (rho) and GFL (1 - rho) siblings using resolved PF dispatch.
// When rho <= 1e-12 or rho >= 1 - 1e-12, zero-share siblings are omitted automatically.
bool split_ibr_ports_uniform(const net::NetworkModel& net,
                             const net::PfResult& pf,
                             const dev::CaseDevices& in,
                             double rho,
                             dev::CaseDevices& out,
                             PortSplitSummary& summary_out,
                             std::string& err_out);

// Applies discrete subset GFM mask (1 = GFM, 0 = GFL) to an explicit port CaseDevices copy.
bool apply_discrete_gfm_mask(const dev::CaseDevices& in,
                             const std::vector<int>& gfm_mask,
                             dev::CaseDevices& out);

} // namespace gfl::analysis

#endif // GFL_HYBRID_ANALYSIS_PORT_SPLITTER_H
