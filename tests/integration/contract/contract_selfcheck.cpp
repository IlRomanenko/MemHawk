#include "itest_support.h"
#include "workloads/selfcheck.h"

#include <cstdio>

int main(int argc, char* argv[])
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: contract_selfcheck <case>\n");
        return 2;
    }

    itest::Init("contract_selfcheck");
    return itest::workload::RunSelfcheck(argv[1]);
}
