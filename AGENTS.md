# MemHawk repository instructions

## Human-only source

Humans maintain `source/`. Agents may read and audit this tree and run builds and tests. Leave implementation changes, generated source changes committed to the repository, and test changes under `source/` to the human maintainers.

Record core findings and proposed fixes in the git-ignored local audit directory. Include the affected code, the conditions that trigger the issue, and the evidence behind the finding.

For work under `tests/`, follow [the test instructions](tests/AGENTS.md).

## Running checks

Run checks from a folder under `out/`, not from the repository root. A process under the profiler leaves its log and profile files in its working directory, and `out/` is ignored by git.
