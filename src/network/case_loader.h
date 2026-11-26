#ifndef GFL_HYBRID_NETWORK_CASE_LOADER_H
#define GFL_HYBRID_NETWORK_CASE_LOADER_H

#include "network/network_model.h"

#include <string>

namespace gfl::net {

// Load declarative network.json OR legacy MATPOWER/pf_case case.json into NetworkModel.
bool load_network_from_json_file(const std::string& path, NetworkModel& out, std::string& err_out);
bool load_network_from_json_string(const std::string& text, NetworkModel& out, std::string& err_out);

} // namespace gfl::net

#endif // GFL_HYBRID_NETWORK_CASE_LOADER_H
