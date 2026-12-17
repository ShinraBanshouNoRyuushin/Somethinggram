#include "tsb_bootstrap.hpp"
#include "tsb_runtime.hpp"

namespace TeleStream::Bootstrap {

ScopedRuntime::ScopedRuntime(int argc, char** argv) {
    TeleStreamRuntime::instance().start(argc, argv);
}

ScopedRuntime::~ScopedRuntime() {
    TeleStreamRuntime::instance().shutdown();
}

} // namespace TeleStream::Bootstrap
