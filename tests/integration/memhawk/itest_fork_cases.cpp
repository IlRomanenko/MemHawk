#include "itest_support.h"
#include "../contract/workloads/fork_cases.h"

int main(int argc, char* argv[])
{
    itest::Init("itest_fork_cases");

    if (argc > 1 && std::strcmp(argv[1], "--child") == 0)
    {
        itest::CheckMode(itest::Mode::Preload);
        return itest::workload::RunForkChild();
    }

    itest::CheckMode(itest::Mode::Preload);

    // The registration provides the workload's three options as variables, and
    // all three are required (register_fork_cases in CMakeLists.txt):
    //   ITEST_CHILD_MEMHAWK_OPTS - the children's full MEMHAWK_OPTS: its
    //                              logging.log_dir names ITEST_CHILD_OUT and no
    //                              file name is given, so the profiler's default
    //                              file name applies inside that directory
    //   ITEST_CHILD_OUT          - the directory the children's profiles go to
    //   ITEST_PROFILE            - the parent's .binpb path
    const char* childOpts = std::getenv("ITEST_CHILD_MEMHAWK_OPTS");
    ICHECK(childOpts != nullptr, "ITEST_CHILD_MEMHAWK_OPTS is not set");
    const char* childOutEnv = std::getenv("ITEST_CHILD_OUT");
    ICHECK(childOutEnv != nullptr, "ITEST_CHILD_OUT is not set");
    const char* profilePath = std::getenv("ITEST_PROFILE");
    ICHECK(profilePath != nullptr, "ITEST_PROFILE is not set");

    itest::workload::ForkCaseOptions options;
    options.childMemhawkOpts = childOpts;
    options.childOut = childOutEnv;
    options.parentProfile = profilePath;
    options.programName = argv[0];
    return itest::workload::RunForkCases(options);
}
