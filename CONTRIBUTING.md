# Contributing to Syzygy

## Branches and review

Start each change from `main` on a short-lived topic branch. Use `codex/<topic>` for integration, audio, MIDI and shared-booth work and `deepseek/<topic>` for waveform and library UI performance. Use separate local worktrees. Open a draft pull request early with the affected code, current baseline, evidence, and outstanding checks. Keep unrelated changes in separate pull requests. The release integrator reviews changes before they land on `main`. Use issues for cross-cutting work and record ownership before working in overlapping files.

Provide exact build and test commands, expected output, the source commit, and whether the test used real devices, loopback, or simulation. For performance changes include baseline and candidate measurements under the same load. Generate test tracks and libraries. Keep profiles, actual recordings, credentials, imported archives, and private test evidence local.

## Windows development

Use Visual Studio 2022 Build Tools with C++ x64, CMake 3.22 or newer, JUCE 8.0.12, Python 3, Node 24 with SQLite support, and the project's verified native-engine runtime obtained from the maintainer. Place external tools and untracked fixtures under a local directory. Configure the GUI and policy targets from `native-frontend/CMakeLists.txt`. For portable development builds use `python native-frontend/tools/build.py --help` and supply the paths to those dependencies. The room service can be tested independently with `node --test services/private/server.test.mjs services/private/public.test.mjs`.

The project verifies the local product identity policy before packaging. Copy the approved policy to `provenance/product-identity-policy.json` from the maintainer's development checkout, or pass its path with `--source-policy` to the build helper. Use a private profile and software-only tests when unattended. Do not open physical devices or deploy the public room service from a test.

## Acceptance

A successful unit test, offline audio render, or local room test establishes only its own scope. Record which physical MIDI, audio routing, listening, separate-network and macOS checks remain. Avoid changing the pinned engine, protocol or release bundle as part of unrelated UI work.
