#include "control.h"
#include "matterm_build_hash.h" // Written by a build step (cmake/BuildHash.cmake).
#include "version.h"

namespace mtd {

Version ownVersion() {
    Version v;
    v.format = kControlFormat;
    v.breaking = kControlBreaking;
    v.additive = kControlAdditive;
    v.hash = MATTERM_BUILD_HASH;
    return v;
}

std::string welcomeBuild(std::string_view program, const Version &v) {
    return std::string(program) + " " + toString(v);
}

} // namespace mtd
