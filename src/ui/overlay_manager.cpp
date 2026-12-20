#include "ui/overlay_manager.hpp"

namespace ivcoop::ui {

void OverlayManager::TogglePanel(Panel p) noexcept {
    active_ = (active_ == p) ? Panel::None : p;
}

void OverlayManager::Render() {
    // Dear ImGui D3D9 rendering hook binds MenuState() on the render thread (Phase 1/4 UI integration).
}

} // namespace ivcoop::ui
