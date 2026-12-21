// The non-modal tray panel stays open across site actions.
#pragma once

#include <windows.h>
#include <string>

namespace pulsa::tray {

struct View;

namespace windows {

using ActionHandler = void (*)(std::string id);

void show_panel(HWND owner, POINT anchor, const View& view, ActionHandler choose);
void update_panel(const View& view);
void animate_panel(unsigned frame);
bool panel_input(const MSG& message);

}  // namespace windows
}  // namespace pulsa::tray
