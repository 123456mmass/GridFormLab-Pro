#include "methods/external_callback_method.h"

namespace gfl::methods {

void ExternalCallbackMethod::on_init(const SystemSnapshotView& view) {
    if (on_init_cb_) on_init_cb_(view);
}

void ExternalCallbackMethod::on_event(const ScheduledEvent& ev, const SystemSnapshotView& view) {
    if (on_event_cb_) on_event_cb_(ev, view);
}

void ExternalCallbackMethod::on_step_decision(const SystemSnapshotView& view, ControlActionQueue& actions) {
    if (on_step_cb_) on_step_cb_(view, actions);
}

void ExternalCallbackMethod::on_finish(const SystemSnapshotView& view) {
    if (on_finish_cb_) on_finish_cb_(view);
}

} // namespace gfl::methods
