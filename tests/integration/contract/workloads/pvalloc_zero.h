#pragma once

namespace itest::workload
{

// The pvalloc(0) contract: the call page-rounds, so the block is page-aligned,
// registered by its usable size. jemalloc 5.4.0 does not keep it once its
// small bins are in use, so the workload runs under the allocators that do.
int RunPvallocZero();

} // namespace itest::workload
