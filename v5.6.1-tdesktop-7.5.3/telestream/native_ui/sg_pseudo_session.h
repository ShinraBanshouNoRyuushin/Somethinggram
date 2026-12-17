/*
Somethinggram — Ground-Up Client-Side Telegram DC Post-Authentication Session Mimic
& Exhaustive Point-to-Point LBBDSA Audit Driver (--sg-lbbdsa-pseudo-session / --sg-lbbdsa-full-audit).

Strictly gated behind CLI flags (--sg-lbbdsa-pseudo-session, --sg-lbbdsa-full-audit)
or environment variables (SG_LBBDSA_PSEUDO_SESSION=1, SG_LBBDSA_FULL_AUDIT=1).
Zero impact on normal production launches.
*/
#pragma once

namespace Window {
class Controller;
} // namespace Window

namespace Settings {

void StartLbbdsaPseudoSession(not_null<Window::Controller*> window);

} // namespace Settings
