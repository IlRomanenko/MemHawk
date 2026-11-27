#include "itest_support.h"
#include "workloads/cpp_new_delete.h"

int main()
{
    itest::Init("contract_cpp_new_delete");
    return itest::workload::RunCppNewDelete();
}
