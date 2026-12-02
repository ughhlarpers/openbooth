# Syzygy

**A native DJ application for solo sets and a shared four-deck booth over the internet.**

![Status](https://img.shields.io/badge/status-pre--1.0%20development-orange)
![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20(planned)-blue)

Load tracks from local audio files, a rekordbox collection, or a USB export—then mix solo or share a live four-deck booth with another DJ using a room code. Instead of streaming compressed audio back and forth, **each DJ renders the master output locally** on their own machine, enabling real private headphone cueing with a compatible audio interface.

---

## Key Features

* **Four-Deck Performance** — Full transport controls, beatgrids, hot cues, loops, tempo controls, mixer EQ, and effects.
* **Shared Remote Booth** — Join a session via room code to share transport, cue banks, and mixer controls in real time. The room service handles connection setup and automatically relays traffic when a direct peer-to-peer connection isn't available.
* **rekordbox & Library Ready** — Browse playlists, import existing waveforms and beatgrids from rekordbox collections or USB exports, analyze local tracks, and edit beatgrids live while a track is playing.
* **Hardware & MIDI Support** — Built-in MIDI Learn highlights mappable controls directly on screen. Windows development builds include ready-to-use **CDJ-3000** and **DJM-A9** presets.
* **Clean Local Recording** — Record the master programme locally without bleeding your headphone cue channel into the mix.

---

## Development Status

Syzygy is actively moving toward its **1.0 release**.

| Area | Status |
| :--- | :--- |
| Playback, recording, library, MIDI, and local shared-booth | Automated test coverage on Windows dev builds |
| Separate-network remote sessions | In validation |
| Physical hardware behavior & live audio quality | In validation |
| macOS support | Planned / In validation |

---

## Path to Open Source

Syzygy's goal is to be a fully open-source application that anyone can build, inspect, and contribute to. Current development builds still rely on a separately supplied native audio runtime. Before the full source release, the project requires:

- [ ] A buildable open-source audio engine
- [ ] Documented build dependencies
- [ ] A finalized open-source project license

---

## Join Development

* **Ideas & Questions:** Start a thread in [Discussions](https://github.com/ughhlarpers/syzygy/discussions)
* **Bugs & Tasks:** Browse [Issues](https://github.com/ughhlarpers/syzygy/issues) and [Open Pull Requests](https://github.com/ughhlarpers/syzygy/pulls)
* **Contributing Code:**
  * **Humans:** Read the [Contribution Guide](CONTRIBUTING.md)
  * **Coding Agents:** Start with [AGENTS.md](AGENTS.md)
