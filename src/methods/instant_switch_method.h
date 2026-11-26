#ifndef GFL_HYBRID_METHODS_INSTANT_SWITCH_METHOD_H
#define GFL_HYBRID_METHODS_INSTANT_SWITCH_METHOD_H

#include "gfl_hybrid/config.h"
#include "gfl_hybrid/method_interface.h"

#include <string>

namespace gfl::methods {

class InstantSwitchMethod final : public IMethod {
public:
    explicit InstantSwitchMethod(const MethodConfig& cfg);

    const std::string& name() const override { return name_; }
    void on_init(const SystemSnapshotView& view) override;
    void on_event(const ScheduledEvent& ev, const SystemSnapshotView& view) override;
    void on_step_decision(const SystemSnapshotView& view, ControlActionQueue& actions) override;

private:
    std::string name_ = "instant";
    MethodConfig cfg_;
    bool armed_ = false;
    bool triggered_ = false;
};

} // namespace gfl::methods

#endif // GFL_HYBRID_METHODS_INSTANT_SWITCH_METHOD_H
