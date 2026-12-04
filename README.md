# OpenBooth

**A native DJ application for solo sets and a shared four-deck booth over the internet.**

![Status](https://img.shields.io/badge/status-pre--1.0%20development-orange)
![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20preview-blue)

Load tracks from local audio files, a rekordbox collection, or a USB export—then mix solo or share a live four-deck booth with another DJ using a room code. Instead of streaming compressed audio back and forth, **each DJ renders the master output locally** on their own machine, enabling real private headphone cueing with a compatible audio interface.

---

**Trying a Windows preview?** Start with the [native user guide](native-frontend/README.md).

## Key Features

* **Four-Deck Performance** — Full transport controls, beatgrids, hot cues, loops, tempo controls, mixer EQ, and effects.
* **Shared Remote Booth** — Join a session via room code to share transport, cue banks, and mixer controls in real time. The room service handles connection setup and automatically relays traffic when a direct peer-to-peer connection isn't available.
* **rekordbox & Library Ready** — Browse playlists, import existing waveforms and beatgrids from rekordbox collections or USB exports, analyze local tracks, and edit beatgrids live while a track is playing.
* **Hardware & MIDI Support** — Built-in MIDI Learn highlights controls directly on screen. Windows previews include **CDJ-3000** and **DJM-A9** presets for hardware testing.
* **Local Recording** — Save the programme to WAV. The software acceptance suite measures separation from the private headphone bus.

---

## Development Status

OpenBooth is actively moving toward its **1.0 release**.

| Area | Status |
| :--- | :--- |
| Playback, recording, library, MIDI, and local shared-booth | Automated test coverage on Windows dev builds |
| Separate-network remote sessions | Current native build awaits a two-network booth test |
| Physical hardware behavior & live audio quality | Awaiting attended equipment and listening checks |
| macOS support | Earlier Apple Silicon and Intel software builds verified. Current candidate and physical booth acceptance pending. |

See [booth acceptance](native-frontend/docs/BOOTH-ACCEPTANCE.md) for the physical MIDI, audio routing, and listening checks.

---

## Path to Open Source

OpenBooth's goal is to be a fully open-source application that anyone can build, inspect, and contribute to. The native desktop and its audio engine build from source. The [contribution guide](CONTRIBUTING.md) lists the tools and build commands. A project license and release acceptance are pending.

- [x] Buildable source audio engine
- [x] Documented build dependencies
- [ ] A finalized open-source project license

---

## Join Development

* **Ideas & Questions:** Start a thread in [Discussions](https://github.com/ughhlarpers/openbooth/discussions)
* **Bugs & Tasks:** Browse [Issues](https://github.com/ughhlarpers/openbooth/issues) and [Open Pull Requests](https://github.com/ughhlarpers/openbooth/pulls)
* **Contributing Code:**
  * **Humans:** Read the [Contribution Guide](CONTRIBUTING.md)
  * **Coding Agents:** Start with [AGENTS.md](AGENTS.md)
