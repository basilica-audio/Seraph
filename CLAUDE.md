# Seraph — choir and vocal processor

Part of the Basilica Audio plugin suite. AU / VST3 / Standalone, JUCE 8.0.18-security, C++20, AGPLv3.
Manufacturer `Yvsv`, plugin code `Srph`, bundle ID `com.yvesvogl.seraph`.

## Where things are
- Signal chain: De-Ess -> Air -> Comp -> Doubler -> Output -> Mix (`src/dsp/SeraphEngine.*`).
- DSP, latency, state migration and real-time rules: `docs/architecture.md`.
- Parameters: `src/params/`. User manual: `docs/manual.md`. Version history: `CHANGELOG.md`.

## Build and test
```sh
export CPM_SOURCE_CACHE="$HOME/.cache/CPM"
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target Tests Seraph_Standalone --parallel 4
ctest --test-dir build --output-on-failure
```
Universal Release builds, pluginval (strictness 10) and `auval` run in CI.

## Guardrails
- Audio thread: no allocation, locks, I/O or logging. Allocate in `prepareToPlay`.
- Never call `setLatencySamples()` from the audio thread; publish the value and let the message thread report it.
- The default configuration reports 0 latency. Double Mode Shift and De-Ess Lookahead add latency and are not automatable.
- Never rename or reorder parameter IDs.
- New DSP needs tests: null/reference, NaN/Inf without `reset()`, state round-trip, latency.
- `main` is protected: feature branch, pull request, green CI, Conventional Commits.
