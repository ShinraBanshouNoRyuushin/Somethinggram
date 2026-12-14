#pragma once

namespace TeleStream::Bootstrap {

// Minimal C++20-compatible ABI facade so upstream tdesktop .cpp files
// never pull in Windows/Winsock/C++23/nlohmann headers (preserving warm sccache).
class ScopedRuntime {
public:
    ScopedRuntime(int argc, char** argv);
    ~ScopedRuntime();
    ScopedRuntime(const ScopedRuntime&) = delete;
    ScopedRuntime& operator=(const ScopedRuntime&) = delete;
};

// Attached on the Qt6 GUI thread inside Core::Sandbox::start() after _application->run().
void attachQtUi(void* qapp_ptr);

// Detached cleanly inside Core::Sandbox::finish() before _application teardown.
void detachQtUi();

// Toggle or show the native Qt6 TeleStream Control Room window.
void toggleControlRoom();

} // namespace TeleStream::Bootstrap
