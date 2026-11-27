#include "itest_support.h"
#include "workloads/cpp_new_delete.h"

#include <string_view>

int main(int argc, char** argv)
{
    itest::Init("contract_cpp_new_delete");
    if (argc == 2 && std::string_view(argv[1]) == "--new-handler")
    {
        return itest::workload::RunCppNewHandler();
    }
    return itest::workload::RunCppNewDelete();
}
