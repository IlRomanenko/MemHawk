# MemHawk test instructions

## Integration suites

- Put allocator-neutral API and behavior assertions in `integration/contract/`. Keep those binaries independent of MemHawk headers, libraries, and runtime configuration. Run them with glibc and the optional allocators available on the host.
- Put MemHawk symbol binding, header, run-mode, and emitted-profile assertions in `integration/memhawk/`.
- Share allocator-neutral workload bodies through `integration/contract/workloads/`. Use thin entry points and the existing ledger hooks for the profiler-specific checks.
- Give each process that writes a profile its own output path. For negative controls, require the expected exit status, signal, or diagnostic. Keep workload calls observable in optimized builds.

## Verification and coordination

- Use the `ReleaseWithTests` preset. Run the affected CTest registrations and verify both the `contract` and `itest` labels when a shared workload or registration helper changes.
- When working alongside another agent, agree on ownership of shared files and build directories before writing to them. Have an independent reviewer inspect test changes and address their findings before handing off.

See the [integration test guide](integration/README.md) for build commands, labels, and run modes.
