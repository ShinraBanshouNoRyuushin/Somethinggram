#include "tsb_bootstrap.hpp"
#include "tsb_runtime.hpp"
#include "tsb_control_room.hpp"

#include <QtWidgets/QApplication>

namespace TeleStream::Bootstrap {

namespace {
ControlRoomController* g_control_room = nullptr;
} // namespace

ScopedRuntime::ScopedRuntime(int argc, char** argv) {
    TeleStreamRuntime::instance().start(argc, argv);
}

ScopedRuntime::~ScopedRuntime() {
    detachQtUi();
    TeleStreamRuntime::instance().shutdown();
}

void attachQtUi(void* qapp_ptr) {
    if (g_control_room) return;
    auto* app = static_cast<QApplication*>(qapp_ptr);
    if (!app) return;
    g_control_room = new ControlRoomController(app);
    if (TeleStreamRuntime::instance().showPanelOnStart()) {
        g_control_room->showAndRaise();
    }
}

void detachQtUi() {
    if (!g_control_room) return;
    delete g_control_room;
    g_control_room = nullptr;
}

void toggleControlRoom() {
    if (g_control_room) {
        g_control_room->toggle();
    }
}

} // namespace TeleStream::Bootstrap
