# Native runtime

The C++ runtime receives jobs over a line-delimited JSON connection with Node.js. `agent/engine.cpp` owns API calls and saved state. `agent/navigation.cpp` verifies movement, stairs, bridges, and short resource passages. Ore, drops, trees, and surface resources have separate collection files. `agent/workshop.cpp` handles recipes, furnace batches, containers, and temporary-station backfill. `agent/work.cpp` dispatches jobs and stores fishbone progress.

The [architecture and troubleshooting guide](../docs/native-architecture.md) describes behavior, recovery, and the log events for these modules.

## Terrain planner

`terrain_flatten.cpp` is a dependency-free C++17 planner. It receives scanned
blocks and emits candidate `dig` and `place` operations. The runtime performs
the actual public API calls, so the planner cannot bypass the competition API.

Build with `./native/build.ps1` on Windows. Set `TERRAIN_PLANNER_BIN` when the
executable is stored elsewhere.
