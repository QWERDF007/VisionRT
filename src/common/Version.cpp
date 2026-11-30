#include "common/Version.h"

#include <common/VersionDef.h>
#include <common/detail/BuildTime.h>
#include <common/detail/VersionUtils.h>
#include <visionrt/contracts/Version.h>

namespace visionrt {

std::string GetVersionString()
{
    return VISIONRT_VERSION_STRING;
}

std::string GetBranchString()
{
    return VISIONRT_BRANCH;
}

std::string GetCommitHashString()
{
    return VISIONRT_COMMIT;
}

std::string GetBuildTimeString()
{
    return VISIONRT_BUILD_TIME;
}

std::string GetFullVersionString()
{
    std::string s = VISIONRT_VERSION_STRING;
    s += " - [";
    s += VISIONRT_BRANCH;
    s += "] - (";
    s += VISIONRT_COMMIT;
    s += ")";
    return s;
}

ComponentBuildInfo GetHostBuildInfo()
{
    return ComponentBuildInfo{VISIONRT_VERSION_STRING, VISIONRT_COMMIT, VISIONRT_BUILT_AT_EPOCH};
}

ComponentBuildInfo GetContractsVersion()
{
    const auto &info = visionrt::contracts::versionInfo();
    return ComponentBuildInfo{
        info.version ? info.version : "",
        info.commit ? info.commit : "",
        info.built_at_epoch,
    };
}

VersionInfo GetVersion()
{
    const auto contracts = GetContractsVersion();
    VersionInfo info;
    info.major                = VISIONRT_VERSION_MAJOR;
    info.minor                = VISIONRT_VERSION_MINOR;
    info.patch                = VISIONRT_VERSION_PATCH;
    info.tweak                = VISIONRT_VERSION_TWEAK;
    info.suffix               = VISIONRT_VERSION_SUFFIX;
    info.branch               = VISIONRT_BRANCH;
    info.commit               = VISIONRT_COMMIT;
    info.build_time           = VISIONRT_BUILD_TIME;
    info.version_string       = VISIONRT_VERSION_STRING;
    info.full_string          = GetFullVersionString();
    info.contracts_version    = contracts.version;
    info.contracts_commit     = contracts.commit;
    return info;
}

} // namespace visionrt
