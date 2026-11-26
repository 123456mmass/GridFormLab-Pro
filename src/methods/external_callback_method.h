#ifndef GFL_HYBRID_METHODS_EXTERNAL_CALLBACK_METHOD_H
#define GFL_HYBRID_METHODS_EXTERNAL_CALLBACK_METHOD_H

#include "gfl_hybrid/method_interface.h"

#include <functional>
#include <string>

namespace gfl::methods {

class ExternalCallbackMethod final : public IMethod {
public:
    using InitFn = std::function<void(const SystemSnapshotView&)>;
    using EventFn = std::function<void(const ScheduledEvent&, const SystemSnapshotView&)>;
    using StepFn = std::function<void(const SystemSnapshotView&, ControlActionQueue&)>;
    using FinishFn = std::function<void(const SystemSnapshotView&)>;

    ExternalCallbackMethod(InitFn on_init_cb = {},
                           EventFn on_event_cb = {},
                           StepFn on_step_cb = {},
                           FinishFn on_finish_cb = {},
                           std::string label = "external")
        : name_(std::move(label)),
          on_init_cb_(std::move(on_init_cb)),
          on_event_cb_(std::move(on_event_cb)),
          on_step_cb_(std::move(on_step_cb)),
          on_finish_cb_(std::move(on_finish_cb)) {}

    const std::string& name() const override { return name_; }
    void on_init(const SystemSnapshotView& view) override;
    void on_event(const ScheduledEvent& ev, const SystemSnapshotView& view) override;
    void on_step_decision(const SystemSnapshotView& view, ControlActionQueue& actions) override;
    void on_finish(const SystemSnapshotView& view) override;

private:
    std::string name_;
    InitFn on_init_cb_;
    EventFn on_event_cb_;
    StepFn on_step_cb_;
    FinishFn on_finish_cb_;
};

} // namespace gfl::methods

#endif // GFL_HYBRID_METHODS_EXTERNAL_CALLBACK_METHOD_H
