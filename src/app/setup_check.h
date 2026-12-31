// What happens after the setup WiFi got the device online: is the clock
// there, do prices come, does Kraken accept the key - and then the settings
// are stored. Runs in the portal's task and blocks for seconds.

#pragma once

#include "setup_portal.h"

namespace setup_check {

// A setup_portal::Check. Stores in every case in which the WiFi works:
//  - key accepted, or could not be tested (no internet): stored as entered;
//  - key rejected: WiFi stored, the key the device had before is kept.
setup_portal::Verdict run(const setup_portal::Entry &e, config_store::Values *base, setup_portal::Report report,
                          void (*pump)());

}  // namespace setup_check
