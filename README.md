# Syzygy

A native DJ application for solo sets and a shared four-deck booth over the internet.

Load tracks from audio files, a rekordbox collection, or a USB export. Play and mix in the same booth as another DJ using a room code. Each participant renders the programme on their own computer and can use private headphone cueing with a compatible audio setup.

- **Perform.** Four decks with beatgrids, hot cues, loops, tempo controls, mixer EQ, and effects.
- **Prepare.** Browse playlists, reuse exported waveforms and grids, analyze local tracks, and edit a beatgrid while it plays.
- **Play together.** Share transport, cue banks, and mixer controls. The room service handles connection setup and can relay traffic when a direct connection is unavailable.
- **Use your gear.** MIDI Learn highlights controls on screen. Windows development builds include CDJ-3000 and DJM-A9 presets.
- **Record.** Save the programme locally while keeping headphone cueing separate.

## Development status

Windows development builds have automated playback, recording, library, MIDI, and local shared-booth coverage. Separate-network sessions, physical hardware behavior, audio quality under live use, and macOS support are still being validated. The 1.0 release is in development.

## Open-source release

Syzygy's goal is a fully open-source application that anyone can build and contribute to. The native development build can compile its audio engine from source. Compatibility builds also support a separately supplied legacy engine. See the contribution guide for build dependencies. A project license and release validation are still pending.

## Join development

- **Ask a question or suggest a feature.** Start in [Discussions](https://github.com/ughhlarpers/syzygy/discussions).
- **Report a bug or find work.** Check [Issues](https://github.com/ughhlarpers/syzygy/issues) and [open pull requests](https://github.com/ughhlarpers/syzygy/pulls).
- **Contribute a change.** Follow the [human contribution guide](CONTRIBUTING.md). Coding agents should start with [AGENTS.md](AGENTS.md).
