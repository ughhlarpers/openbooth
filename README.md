<p align="center">
  <img src="native-frontend/Resources/syzygy-512.png" alt="" width="88">
</p>

<h1 align="center">Syzygy</h1>

<p align="center"><strong>One shared DJ booth. Four decks. Your own headphones.</strong></p>

<p align="center">
  <a href="#inside-the-booth">Inside the booth</a> ·
  <a href="#preview-status">Preview status</a> ·
  <a href="CONTRIBUTING.md">Contribute</a>
</p>

Mix a set offline, or give another DJ a room code and hand them the same booth. Both of you can move a fader, fire a hot cue, or fix a beatgrid while the track plays. Each computer renders the mix locally, and each DJ chooses what to hear in their headphones.

![Syzygy’s native desktop preview showing four decks loaded with a generated demo track, a central mixer, and the library browser](.github/media/native-booth-preview.png)

## Inside the booth

- **Make the mix yours.** Four decks with tempo and jog controls, hot cues, beat jumps, loops, channel EQ and effects. Use your headphones to prepare a transition while the programme keeps playing.
- **Bring the library you already use.** Drop in audio files or browse playlists from an installed rekordbox collection or USB export. Syzygy reads prepared waveforms, grids and cues when available. It can analyze unprepared tracks and edit the grid during playback.
- **Trade controls over distance.** The room shares the decks, mixer and active cue banks. The clients prefer a direct connection, with an application relay when they need it. Sets are rendered on each DJ’s computer. The room service can relay track data.
- **Map by touching the controls.** MIDI Learn highlights controls on the booth. Preview presets support MIDI input for the CDJ-3000 and DJM-A9, and mappings can be saved per input.
- **Capture your side of the set.** Save the shared programme as a local stereo recording. Each DJ controls their own recording and headphone CUE.

## Preview status

**1.0 is in development.** Windows and macOS development builds use a native JUCE desktop. The integrated source-engine previews have exercised playback, recording and room recovery in automated testing. Hosted testing has also exercised Windows-to-macOS connections. Physical audio and controller response, listening quality and longer sessions from separate residential networks still need acceptance.

If you have a preview ZIP, extract the full archive before launching. For room testing, use matching client builds. Contact the maintainers through Discussions for the current preview and test scope. [Discussions](https://github.com/ughhlarpers/syzygy/discussions)

The project is working toward a free, fully open-source release that anyone can build, fork and contribute to. Check the contribution guide for the current branch’s build dependencies. The project license and final source-release packaging are still pending. [Build and contribution guide](CONTRIBUTING.md)

## Build it with us

- **DJs and testers.** Ask a question or share what happened with your build, operating system and setup. [Discussions](https://github.com/ughhlarpers/syzygy/discussions) · [Report an issue](https://github.com/ughhlarpers/syzygy/issues)
- **Contributors.** Pick an issue and check for work in progress before opening a branch. [Contribution guide](CONTRIBUTING.md) · [Pull requests](https://github.com/ughhlarpers/syzygy/pulls)
- **Coding agents.** Start with the repository instructions, the assigned issue and the active pull request. [Agent guide](AGENTS.md)
