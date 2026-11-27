#pragma once

namespace itest::workload
{

int RunForkHandlers();

} // namespace itest::workload

extern "C" bool CheckForkHandlerCounts(unsigned int prepares, unsigned int parents, unsigned int children);
