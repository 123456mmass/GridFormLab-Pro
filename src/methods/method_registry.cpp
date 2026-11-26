#include "methods/method_registry.h"

#include "methods/adaptive_restoration/adaptive_method.h"
#include "methods/external_callback_method.h"
#include "methods/fixed_mode_method.h"
#include "methods/instant_switch_method.h"

#include <algorithm>
#include <cctype>

namespace gfl::methods {

std::unique_ptr<IMethod> create_method(const MethodConfig& cfg,
                                       engine::SimulationSession* session) {
    std::string k = cfg.name;
    for (char& ch : k) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

    if (k == "fixed" || k == "fixed_gfl" || k == "fixed_gfm") {
        return std::make_unique<FixedModeMethod>();
    }
    if (k == "instant" || k == "instant_switch") {
        return std::make_unique<InstantSwitchMethod>(cfg);
    }
    if (k == "external") {
        return std::make_unique<ExternalCallbackMethod>();
    }
    return std::make_unique<AdaptiveRestorationMethod>(cfg, session);
}

std::vector<std::string> list_registered_methods() {
    return {
        "fixed",
        "instant",
        "adaptive_restoration",
        "external"
    };
}

} // namespace gfl::methods
