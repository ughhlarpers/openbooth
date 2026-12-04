# OpenBooth

**A native DJ booth for solo sets and remote B2B.**

Mix on one, two, or four decks. Work from local files, rekordbox collections, or USB exports. In a shared room, each booth renders its own audio, so DJs can use private headphone cueing with a compatible four-output interface.

**[Download OpenBooth 0.10.3 for Windows x64](https://github.com/ughhlarpers/openbooth/releases/tag/v0.10.3)** · [Windows user guide](native-frontend/README.md)

Choose the per-user installer or extract the full portable ZIP and launch **OpenBooth.exe**. This release is unsigned. Windows SmartScreen can show an unrecognized-app prompt. SHA-256 checksums are included with the downloads.

![OpenBooth four-deck layout with horizontal waveforms, a center mixer and the Library button at the bottom](docs/gallery/wave-3band.png)

## At the booth

- **Library at the bottom center.** Search tracks, browse playlists, check Camelot matches, or drag a track onto a paused deck. rekordbox and USB imports are read-only.
- **Waveforms that fit your setup.** Switch between per-deck, stacked horizontal, and stacked vertical views. Choose RGB, 3Band, Blue, or one of the other palettes. The overview stays available for seeking.
- **Mix, cue, and record.** Use rotary channel controls, beat and color FX, CDJ-style loop buttons, and stereo WAV recording. Long mixes can play from disk while the other decks stay loaded.
- **Bring your controller.** Start with the bundled CDJ-3000, DJM-A9, or Inpulse 500 mappings, or learn controls on screen. In **Settings → MIDI → Export → Share selected controller**, save a portable preset. The recipient can import it onto their selected input without replacing their other mappings.
- **Make it yours.** Start with one of nine light and dark themes, tweak colors, and share the result as an `.openbooththeme` file.

## Waveform palettes

| RGB | 3Band | Blue |
| --- | --- | --- |
| [![RGB waveform palette](docs/gallery/wave-rgb.png)](docs/gallery/wave-rgb.png) | [![Three-band waveform palette](docs/gallery/wave-3band.png)](docs/gallery/wave-3band.png) | [![Blue waveform palette](docs/gallery/wave-blue.png)](docs/gallery/wave-blue.png) |

<details>
<summary>See the other six waveform palettes</summary>

| Classic | Ocean | Ember |
| --- | --- | --- |
| [![Classic](docs/gallery/wave-classic.png)](docs/gallery/wave-classic.png) | [![Ocean](docs/gallery/wave-ocean.png)](docs/gallery/wave-ocean.png) | [![Ember](docs/gallery/wave-ember.png)](docs/gallery/wave-ember.png) |

| Aurora | Spectrum | Monochrome |
| --- | --- | --- |
| [![Aurora](docs/gallery/wave-aurora.png)](docs/gallery/wave-aurora.png) | [![Spectrum](docs/gallery/wave-spectrum.png)](docs/gallery/wave-spectrum.png) | [![Monochrome](docs/gallery/wave-monochrome.png)](docs/gallery/wave-monochrome.png) |

</details>

<details>
<summary>See all nine booth themes</summary>

| OpenBooth | Midnight | Radar |
| --- | --- | --- |
| [![OpenBooth](docs/gallery/theme-openbooth.png)](docs/gallery/theme-openbooth.png) | [![Midnight](docs/gallery/theme-midnight.png)](docs/gallery/theme-midnight.png) | [![Radar](docs/gallery/theme-radar.png)](docs/gallery/theme-radar.png) |

| Copper | Ultraviolet | Rosewood |
| --- | --- | --- |
| [![Copper](docs/gallery/theme-copper.png)](docs/gallery/theme-copper.png) | [![Ultraviolet](docs/gallery/theme-ultraviolet.png)](docs/gallery/theme-ultraviolet.png) | [![Rosewood](docs/gallery/theme-rosewood.png)](docs/gallery/theme-rosewood.png) |

| Arctic | Daylight | High Contrast |
| --- | --- | --- |
| [![Arctic](docs/gallery/theme-arctic.png)](docs/gallery/theme-arctic.png) | [![Daylight](docs/gallery/theme-daylight.png)](docs/gallery/theme-daylight.png) | [![High Contrast](docs/gallery/theme-high-contrast.png)](docs/gallery/theme-high-contrast.png) |

</details>

<details>
<summary>See layouts, the library, FX and MIDI</summary>

| Horizontal stack | Vertical stack |
| --- | --- |
| [![Horizontal stacked waveforms](docs/gallery/stacked-horizontal.png)](docs/gallery/stacked-horizontal.png) | [![Vertical stacked waveforms](docs/gallery/stacked-vertical.png)](docs/gallery/stacked-vertical.png) |

| Two decks | Library with Beat FX |
| --- | --- |
| [![Two decks](docs/gallery/two-deck-booth.png)](docs/gallery/two-deck-booth.png) | [![Beat FX and the library](docs/gallery/library-fx.png)](docs/gallery/library-fx.png) |

| Theme editor | MIDI mappings |
| --- | --- |
| [![Theme editor](docs/gallery/theme-editor.png)](docs/gallery/theme-editor.png) | [![MIDI panel](docs/gallery/midi-mappings.png)](docs/gallery/midi-mappings.png) |

</details>

Screenshots use test tracks and simulated devices.

## Release status

OpenBooth is in pre-1.0 development. This release targets Windows x64. Windows software playback, recording, library and MIDI tests are covered by the development suites. Attended hardware, macOS for this release, and separate-network booth verification are pending. See the [booth acceptance guide](native-frontend/docs/BOOTH-ACCEPTANCE.md).

[Build and contribute](CONTRIBUTING.md) · [Report an issue](https://github.com/ughhlarpers/openbooth/issues) · [Code and asset provenance](docs/OPENBOOTH-PROVENANCE.md)

The native desktop and audio engine build from source. A project-wide open-source license is still pending. Dependency notices ship with the app.

## Contribute

See the [contribution guide](CONTRIBUTING.md) for build instructions, bug reports, sharing controller presets and themes, and the manual pull request review process.

Join the [OpenBooth Discord](https://discord.gg/rf7XgaB2s) for setup help, controller presets, and development chat.
