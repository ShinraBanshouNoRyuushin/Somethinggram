#pragma once

#include <cstddef>
#include <string_view>

namespace TeleStream::Security {

// Zero-trust loopback streaming invariants (enforced across all TeleStream modules)
inline constexpr std::string_view kLoopbackBindAddress = "127.0.0.1";
inline constexpr bool kAllowNonLoopbackBind = false;
inline constexpr bool kExposeAuthOrSessionEndpoints = false;
inline constexpr bool kExposeWriteOrMutationEndpoints = false;
inline constexpr bool kRequirePerSessionCsprngToken = true;
inline constexpr std::size_t kSessionTokenBytes = 32; // 256-bit CSPRNG token

// DNS-rebinding protection: only strict loopback Host headers permitted
inline constexpr bool isAllowedLoopbackHost(std::string_view host) noexcept {
    return host == "127.0.0.1"
        || host.starts_with("127.0.0.1:")
        || host == "localhost"
        || host.starts_with("localhost:")
        || host == "[::1]"
        || host.starts_with("[::1]:");
}

} // namespace TeleStream::Security
