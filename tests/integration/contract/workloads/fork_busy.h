#pragma once

namespace itest::workload
{

int RunForkBusy(char* const* execEnvironment);
int RunForkBusyExecChild();

} // namespace itest::workload
