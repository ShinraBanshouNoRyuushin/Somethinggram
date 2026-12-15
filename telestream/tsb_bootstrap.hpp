#pragma once

namespace TeleStream::Bootstrap {

// RAII lifecycle guard installed in Telegram/SourceFiles/main.cpp.
// Starts lib_telestream core engine (config, ConsoleHub, Zero-Trust 127.0.0.1 Range
// streaming server, Split-NIC SOCKS5 relays, MTU Guard, sliding-window cache eviction)
// and guarantees 0-orphan clean teardown on exit.
// All UI is managed natively by Telegram Desktop (settings/sections/settings_telestream.cpp).
class ScopedRuntime {
public:
    ScopedRuntime(int argc, char** argv);
    ~ScopedRuntime();

    ScopedRuntime(const ScopedRuntime&) = delete;
    ScopedRuntime& operator=(const ScopedRuntime&) = delete;
};

} // namespace TeleStream::Bootstrap
