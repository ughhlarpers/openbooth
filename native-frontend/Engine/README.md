# Source-built finite audio renderer

This C++ target reads the desktop application's finite `--offline` JSON and writes interleaved stereo Float32 PCM. It builds from the source here and JUCE core with no engine executable supplied. It uses the existing deck sampler and bounded PCM ownership. The r43 Windows app continues using its verified runtime.

## Build and run

On Windows with MSVC and JUCE 8.0.12, run from the repository root. Set the JUCE path to your checkout.

```powershell
cmake -S native-frontend -B builds/source-renderer -G "Visual Studio 17 2022" -A x64 -DJUCE_SOURCE_DIR=D:/path/to/JUCE -DSYZYGY_BUILD_SOURCE_RENDERER=ON
cmake --build builds/source-renderer --config Release --target SyzygySourceRenderer
```

Run `SyzygySourceRenderer --offline input.json output.f32`. Use 1 or 2 channel planar Float32 files for the source records, absolute PCM paths, sorted events and a declared stereo output. In the finite contract, transport uses a position offset plus elapsed file time. A seek supplies its resolved frame and the matching `at_ns` value. It does not use a device or room clock. Set `"mix":"programme"` and `"block":128` to use the programme mix. The same callback adapter used to pack render quanta delivers the programme in requests of 480 frames by default. Set `callbackFrames` from 1 through 8192 to test different request sizes. Its `strip` events supply normalized `trim`, `low`, `mid`, `high`, `fader` and `curve` values on block boundaries. Rendering requires a destination filesystem that supports hard links, such as NTFS. The destination is published only when the entire output is complete and an existing destination is never replaced.

## Source-only desktop build

The desktop can use the same renderer in-process on its file-render worker. Use the usual Windows build command with `--source-only` in place of `--engine`, and choose a separate build directory. The build manifest identifies this mode and contains no legacy engine executable. Open the desktop, load a track from a file or library and use **RENDER 8s** in the footer. It writes a stereo Float32 file to `Documents/Syzygy Native Renders` at 48 kHz. This button uses Classic Master Tempo, the current channel trim/EQ/faders, and the standard stereo limiter. It shows the result path. In the source-only build, PLAY opens the selected JUCE output for Offline Solo. On Windows it uses WASAPI Shared. On macOS the compiled path uses Core Audio. Choose Stereo for mains on outputs 1-2, or four-channel routing for private CUE on outputs 3-4. An incompatible endpoint fails to open. The recorder uses the separate stereo programme tap.

## Continuous playback controller

`SourcePlayback` consumes prepared PCM on a single control producer and renders on a separate consumer. Transport commands identify the deck's current load generation. Immediate controls take effect at the next generated 128-frame quantum, after any audio already buffered for delivery. Timestamped transport and loop commands use the local callback-entry clock and wait for the first quantum at or after the deadline. Late non-immediate play compensates for elapsed frames. A new placement retires later pending values of its kind on that track. The programme, local mains and private headphone buses remain separate. The controller uses callback frames for sample timing and supports resolved play, pause, seek, rate, loop and Classic Master Tempo, with the existing bend, scratch and paused CDJ motion. A full command queue rejects new commands so the caller can retry.

Build with `-DSYZYGY_BUILD_SOURCE_RENDERER=ON`, then build and run `SyzygySourcePlaybackTests`. Its software sink tests all three stereo buses during four-deck playback, replacement, seek, live loop engagement/resize/exit, Master Tempo pitch, playing nudges, paused scratch, CDJ cue, a closed fader, unload and stop. It opens no device. The isolated `shared-track-playback-acceptance.py --source-software` probe also connects two source graphs to the existing room clock and servo over a loopback relay. This probe leaves hardware-based room audio and Studio Master Tempo disabled. The source jog path uses the standard Scratch and CDJ response and clamps gesture velocity to the tested range. The source-only desktop also exposes the isolated Windows acceptance command `--source-playback-test <absolute-output.json>`. It starts the same desktop deck and mixer control paths against a software output, then verifies a stereo WAV produced by the normal recorder. It invokes the same callback and routing used by the source device preview without opening a device. The standard build still uses the pinned engine. Physical device and listening validation remains pending.

## Verification and limits

Fourteen finite comparisons match the pinned r43 engine byte for byte. They cover unity, gain, rate, reverse, loop, seek, overlapping mono/stereo at mixed rates, and Classic Master Tempo through EOF. The suite also checks sample-exact block splitting, track replacement, five invalid requests, and concurrent publication to the same Unicode path. Run the comparisons with `native-frontend/tools/source-renderer-acceptance.py` using the preserved native goldens and pinned engine.

The source-only desktop rendered 384,000 stereo frames through its normal render worker using a prepared USB-library fixture. A separate four-deck case compares dynamic trim, EQ and faders and limiter overload against native channel-strip and master-limiter processors. Callback requests of 1, 127, 128, 129, 480, 960 and 8192 produce identical output, including a final partial quantum. The fixture was unchanged and no audio device was opened. The finite renderer rejects pitched Studio Master Tempo. The source device preview supports Delay, Echo, Ping Pong and Spiral on deck or master sends. The other effects and hardware-timed shared audio remain pending. Use the standard build for those features.
