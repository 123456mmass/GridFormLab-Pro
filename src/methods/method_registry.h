#ifndef GFL_HYBRID_METHODS_METHOD_REGISTRY_H
#define GFL_HYBRID_METHODS_METHOD_REGISTRY_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"
#include "gfl_hybrid/method_interface.h"

#include <memory>
#include <string>
#include <vector>

namespace gfl::methods {

std::unique_ptr<IMethod> create_method(const MethodConfig& cfg,
                                       engine::SimulationSession* session = nullptr);

std::vector<std::string> list_registered_methods();

} // namespace gfl::methods

#endif // GFL_HYBRID_METHODS_METHOD_REGISTRY_H
