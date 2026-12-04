# Contributing to Syzygy

## Choose a task

Start in [Discussions](https://github.com/ughhlarpers/syzygy/discussions) for questions and ideas. Use [Issues](https://github.com/ughhlarpers/syzygy/issues) for bugs and defined tasks. Check [open pull requests](https://github.com/ughhlarpers/syzygy/pulls) before starting. Comment on an issue with what you plan to change. For a large change, sketch how it should work so maintainers and other contributors can spot overlap early.

## Get a working copy

During private development, contributors with access can use a topic branch in the shared repo. After the public launch, contributors can fork the repository and send a pull request without write access to the original. Choose **Fork** on GitHub, clone your fork, and add the original as `upstream`.

```sh
git clone https://github.com/YOUR-LOGIN/syzygy.git
cd syzygy
git remote add upstream https://github.com/ughhlarpers/syzygy.git
git fetch upstream
git switch -c your-login/short-topic upstream/main
```

Replace `YOUR-LOGIN` and `your-login/short-topic` with your GitHub login and branch name. If you work directly in the shared repo, branch from `origin/main` and use a separate worktree when you have another task in progress.

## Find the code

| Area | Path |
| --- | --- |
| Decks, mixer, waveforms and MIDI | `native-frontend/Source/` |
| Library and analysis | `native-frontend/Library/` |
| Shared transport | `native-frontend/Network/` |
| Room service | `services/private/` |

## Build and test

**Room-service changes** need Node 24. Run this from the repository root. It starts isolated loopback servers and requires no accounts or room-service deployment.

```sh
node --test services/private/server.test.mjs services/private/public.test.mjs
```

**Windows desktop changes** need Visual Studio 2022 Build Tools with C++ x64, CMake 3.22 or newer, JUCE 8.0.12, Python 3, and Node 24 with SQLite support. Use the source engine for ordinary development.

```powershell
python native-frontend/tools/build.py --juce C:/path/to/JUCE --node C:/path/to/node.exe --build builds/windows-native
```

The builder uses the source audio engine by default. Existing commands can also specify `--source-only`. Release archives and Windows compatibility builds with the legacy engine require the maintainer's identity policy. Use `--engine` with the pinned binary in a separate build directory for compatibility work. Pass `--source-policy` to check a development build with that policy.

Windows desktop CI runs the clean source-only build, profile isolation, simulated MIDI Learn and reconnect, library and waveform fallback, recording and local room playback. The four-DJ rehearsal measures the software headphone bus and checks independent programme recordings. The GitHub-hosted runs use fixtures without physical audio or MIDI devices.

**macOS desktop changes** need Xcode, CMake 3.22 or newer, JUCE 8.0.12, Python 3, and a standalone Node 24 binary matching the target Mac.

```sh
python3 native-frontend/tools/build.py --juce /path/to/JUCE \
  --node /path/to/node/bin/node \
  --juce-license /path/to/JUCE/LICENSE.md \
  --node-license /path/to/node/LICENSE \
  --build builds/macos-native
python3 native-frontend/tools/room-transport-acceptance.py \
  --exe "builds/macos-native/SyzygyNative_artefacts/Release/Syzygy Native Preview.app/Contents/MacOS/Syzygy Native Preview" \
  --out test-output/macos-room-transport
```

The builder prints the development app path. `--node-license` must be the `LICENSE` from the same Node distribution as `--node`; the builder rejects a license outside that distribution. Node lives beside the app executable and the JavaScript workers live in the bundle's Resources directory. The first macOS build retrieves and verifies the pinned direct-peer add-on for the bundled Node architecture, then caches the archive in the build directory. Rooms use the authenticated relay if direct connections are unavailable. Developer ID signing, notarization, and physical audio and MIDI checks remain separate.

Use the [macOS acceptance runbook](native-frontend/docs/MACOS-ACCEPTANCE-RUNBOOK.md) to verify a candidate against its build-run commit and record the launch, hardware, and mixed-platform results.

Test with an isolated profile and synthetic audio. Report whether you used loopback, simulation, or physical devices. For performance changes, compare the baseline and candidate under the same load. Keep credentials, user profiles, real recordings, and private test evidence off GitHub.

## Send a change

1. Push your topic branch. On GitHub, open a draft PR against `ughhlarpers/syzygy:main`.
2. Link the issue and explain the user-facing change. Include the test commands, outcomes, and any checks that still need hardware, another network, or macOS.
3. Request review when the patch is ready. Maintainers review and merge changes into `main`. Keep the PR up to date instead of opening a second one for the same task.

If you hand the work to someone else, leave a PR comment with the branch, latest commit, working tests, and next step. For AI-assisted work, point your coding agent to [AGENTS.md](AGENTS.md), the issue and the active PR. Review the patch and its evidence before submitting.
