#include "core/updater/updater.hpp"

#include "core/diagnostics/log.hpp"
#include "core/module_info.hpp"

#include <mutex>

namespace Updater
{
namespace
{
std::mutex g_StatusMutex;
std::string g_StatusMessage = "Local build; auto-update disabled";
} // namespace

void StartBackgroundCheck()
{
    static bool started = false;
    if (started)
        return;
    started = true;

    LOGF("Updater", "Self-update disabled; running local build %s without network downloads", ModuleInfo::Version);
}

std::string GetStatusMessage()
{
    std::lock_guard<std::mutex> lock(g_StatusMutex);
    return g_StatusMessage;
}
} // namespace Updater
