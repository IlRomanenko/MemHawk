#include "../contract/workloads/fork_busy.h"
#include "itest_support.h"

#include <cstdlib>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

int main(int argc, char* argv[])
{
    itest::Init("itest_fork_busy");
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    if (argc == 2 && std::string_view(argv[1]) == "--child")
    {
        return itest::workload::RunForkBusyExecChild();
    }

    const char* childOpts = std::getenv("ITEST_CHILD_MEMHAWK_OPTS");
    const bool childrenHaveProfileDir = childOpts != nullptr && *childOpts != '\0';
    ICHECK(childrenHaveProfileDir, "the exec children need their own profile directory");
    std::string childConfig = std::string("MEMHAWK_OPTS=") + childOpts;
    std::vector<char*> childEnvironment;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        if (!std::string_view(*entry).starts_with("MEMHAWK_OPTS="))
        {
            childEnvironment.push_back(*entry);
        }
    }
    childEnvironment.push_back(childConfig.data());
    childEnvironment.push_back(nullptr);
    return itest::workload::RunForkBusy(childEnvironment.data());
}
