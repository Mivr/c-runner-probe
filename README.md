# c-runner-probe

Throwaway repository for measuring what GitHub-hosted runners can do for a
C code base built with Buck2 and the [c-rigor-gate](https://github.com/Mivr/c-rigor-gate) rules.

It holds a copy of eleven small C library modules (a JSON family and a core
module), the gate as a submodule, and a pinned Buck2 binary under
`tools/probe/bin/`. It is not maintained and may be deleted at any time.
No licence is granted for the module sources.

## Probe tooling

`tools/probe/` holds the measurement scripts and `.github/workflows/` the
workflows that run them on free `ubuntu-24.04` runners with no remote cache:

- `setup.sh`: unpack the pinned Buck2, apply `gate-local-only.patch` to the gate
  checkout (never committed to the gate), print machine facts.
- `leaf.sh <//pkg:lib>...`: the leaf gate in local-only mode, one JSON line per phase.
- `leaf.yml`, `fanout.yml`, `tiers.yml`: manually or push-triggered measurement workflows.

## Crash reporter

`tools/probe/setup.sh` sets `kernel.core_pattern=core` on the runner before any test runs (`COREOFF=0` keeps the
image default). With the image default, Ubuntu's crash reporter is started for every crashing mutant test and
mutation jobs lost their runner at 11 to 12.5 GB of memory; with it off the same jobs passed at 1.5 GB.
