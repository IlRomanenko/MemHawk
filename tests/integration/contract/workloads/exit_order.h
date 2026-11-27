#pragma once

extern "C" bool ExitOrderLibraryReady();

namespace itest::workload
{

int RunExitOrder(bool callExit);

} // namespace itest::workload
