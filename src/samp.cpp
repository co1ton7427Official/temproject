#include "samp.h"

// Values come from version.ini via CMake definitions, so the reported version
// always matches the SAMP-API namespace the plugin was actually linked against.
#ifndef TLD_SAMP_VERSION
#define TLD_SAMP_VERSION "unknown"
#endif
#ifndef TLD_SAMP_NETGAME
#define TLD_SAMP_NETGAME 4057
#endif

constexpr int GetCurrentNetgameVersion() {
    return TLD_SAMP_NETGAME;
}

std::string GetCurrentVersionString() {
    return TLD_SAMP_VERSION;
}
