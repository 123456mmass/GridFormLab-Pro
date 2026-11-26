#ifndef GFL_HYBRID_METHODS_FIXED_MODE_METHOD_H
#define GFL_HYBRID_METHODS_FIXED_MODE_METHOD_H

#include "gfl_hybrid/method_interface.h"

namespace gfl::methods {

class FixedModeMethod final : public IMethod {
public:
    const std::string& name() const override { return name_; }
    void on_init(const SystemSnapshotView&) override {}
    void on_step_decision(const SystemSnapshotView&, ControlActionQueue&) override {}

private:
    std::string name_ = "fixed";
};

} // namespace gfl::methods

#endif // GFL_HYBRID_METHODS_FIXED_MODE_METHOD_H
