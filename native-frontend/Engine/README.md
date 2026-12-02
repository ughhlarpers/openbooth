# Source-built finite audio renderer

This C++ target reads the desktop application's finite `--offline` JSON and writes interleaved stereo Float32 PCM. It builds from the source here and JUCE core with no engine executable supplied. It uses the existing deck sampler and bounded PCM ownership. The r43 Windows app continues using its verified runtime.

## Build and run

On Windows with MSVC and JUCE 8.0.12, run from the repository root. Set the JUCE path to your checkout.

```powershell
cmake -S native-frontend -B builds/source-renderer -G "Visual Studio 17 2022" -A x64 -DJUCE_SOURCE_DIR=D:/path/to/JUCE -DSYZYGY_BUILD_SOURCE_RENDERER=ON
cmake --build builds/source-renderer --config Release --target SyzygySourceRenderer
```

Run `SyzygySourceRenderer --offline input.json output.f32`. Use 1 or 2 channel planar Float32 files for the source records, absolute PCM paths, sorted events and a declared stereo output. In the finite contract, transport uses a position offset plus elapsed file time. A seek supplies its resolved frame and the matching `at_ns` value. It does not use a device or room clock. Rendering requires a destination filesystem that supports hard links, such as NTFS. The destination is published only when the entire output is complete and an existing destination is never replaced.

## Verification and limits

The r43 pinned native comparison matches byte-for-byte for unity, half gain, half rate, 1.1Ãƒâ€”, reverse, loop, seek and a four-deck mix with overlapping mono and stereo records at different sample rates. Also exercised exact control splitting within a block, source replacement, five validation failures and concurrent publication to the same Unicode path. Six additional classic-stretch and semitone cases match through end-of-file, including 24, 44.1 and 48 kHz sources and a loop that ends at the file boundary. The source renderer returns an explicit error for pitched Studio Master Tempo. It is a file renderer, with no production playback, device, FX, recording, monitoring or timing admission.

On WORKPC, `native-frontend/tools/source-renderer-acceptance.py` compares the built file to the preserved native goldens and compares a deterministic four-deck fixture using the pinned native executable. The report separates the eight exact comparisons from classic pitchÃ¢â‚¬â„¢s partial parity.
