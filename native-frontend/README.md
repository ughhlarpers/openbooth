# OpenBooth Windows guide

Run the x64 installer or extract the whole portable ZIP and launch **OpenBooth.exe**. Keep the other portable files beside it. OpenBooth starts in **Offline Solo** and opens the saved audio output. A fresh profile prefers speakers 1–2 and headphones 3–4 on the default device. A stereo device uses speakers 1–2 and displays why private CUE is unavailable. The preview uses a native JUCE interface and the audio engine listed in `build-evidence.json`.

## Start a set

1. Load an audio file onto a paused deck, or use **LIBRARY** at the bottom center to open the library and drag a track onto it. To pick a local file, choose the target deck and select **OPEN FILE** inside the library. Use the deck-count button to open View and choose an automatic, one-, two-, or four-deck layout. Choose A/B or C/D in the two-deck view. Hidden decks keep playing.
2. Open **Settings → Audio** to choose the output device and listening setup while audio is off. For ordinary speakers or a two-channel interface, choose **Stereo output**. For private headphone monitoring, choose **Speakers 1-2 / headphones 3-4** on an output that exposes at least four channels.
3. Press **PLAY** when you’re ready. If you disabled audio, **PLAY** opens the selected output again. Use the channel **LEVEL** knobs to mix and **MASTER** for local speaker level.
4. Use a deck's **CUE** for transport cueing. Use the mixer channel's **CUE** for private headphones, **CUE LEVEL** for headphone volume, and **CUE / MIX** to blend cue with the programme.

**Default system output** tracks the operating system's default. If a device is missing, reconnect it and reopen **Settings → Audio** with audio off, or use **Refresh devices**. **Disable audio** stops local output and finalizes recording. A shared room can keep playing on the other booths. **Enable audio** lets you hear a running room without issuing a deck PLAY command.

## Library and beatgrids

- The bottom-center **LIBRARY** button toggles the library for rekordbox USB exports and installed collections. If automatic discovery misses an installed collection, use **LOCATE** and select its `master.db`. OpenBooth opens the database, playlists, audio and analysis files read-only. You can hide the library for more deck space.
- The library **KEY** column names the reference deck. Filled badges are the same key and outlined badges show adjacent or relative Camelot keys. It follows the playing tempo master when it has a key, then another playing deck or the selected deck.
- Drag a row onto a paused deck or choose a target deck and use **LOAD SELECTED**. From the search field, press Enter to focus the results, Up or Down to select, and Enter to load into the selected deck.
- Scroll over a waveform or use **ZOOM − / +** to change the detail view. Hide those buttons under **View > Waveforms > Show zoom buttons**. Click or drag the overview to seek through the whole track.
- OpenBooth reuses prepared grids, waveforms and cue metadata when available. A track without usable timing is analyzed locally. The analyzer can recognize a supported tempo change. For uncertain timing, keep the waveform and edit the grid manually.
- **GRID** edits take effect as you make them, including during playback. Use **BEAT 1 HERE**, the grid offset buttons, and undo or reset. Convert a variable grid explicitly before scaling it as a constant tempo. Solo grid and cue changes persist in the local OpenBooth profile without modifying the source library.

Tracks above 512 MiB of decoded audio play from disk with a small cache, leaving room for other decks. Local decode supports up to 2 GiB per track. Long files with no imported timing can use a peak waveform and a manually edited beatgrid.

Source-engine decks accept WAV, MP3, FLAC, AIFF and Ogg, with sample rates from 8 to 192 kHz. Windows also supports AAC in M4A through Media Foundation. For room transfer, the sending Windows booth converts supported M4A audio to a temporary lossless WAV within the room's 512 MiB transfer limit.

## Decks, mixer and FX

Open **View** from the deck-count button. **Compact** is the default. **Full**, **Compact**, and **Controller** choose which deck rows are visible. **Deck controls** lets you adjust individual rows and move the overview above the main waveform. **Waveforms** switches between per-deck waveforms, horizontal lanes above the booth, and vertical lanes in the center. **Accent color** changes the shared controls. Choices are saved locally, and hidden controls keep their MIDI assignments.

Use the gear menu to switch between Dark and Light or open **Appearance and colors**. Pick a color, enter an RGB value, or drag the picker for a live preview. Each mode keeps its own palette. **Reset color** restores the selected color, and **Reset theme** restores the selected mode. Appearance changes apply locally to the display. Track metadata and imported cue data keep their original values. The same menu opens Audio, MIDI, Room, Recording and takes, Stream output, and Performance.

The preset picker in **Appearance and colors** includes OpenBooth, Midnight, Radar, Copper, Ultraviolet, Rosewood, Arctic, Daylight and High Contrast. To keep a palette, enter a name and choose **Save theme**. **Export** creates a portable `.openbooththeme` file with the current dark and light palettes. **Import** adds a shared theme to your local list and applies it.

**Waveform color presets** changes just the waveform palette in the active mode. Choose **RGB** to use imported RGB colors when available, **3Band** for separate low, mid, and high colors on three-band data, or **Blue** for a single blue hue. An RGB-only track keeps its imported colors in 3Band. Classic, Ocean, Ember, Aurora, Spectrum and Monochrome are also available. Use the color picker to edit the individual waveform bands or the imported RGB tint. Saved themes include these colors.

- The deck panel selector switches between **Hot cues**, **Loops**, **Beat jump** and **Options**. **Options** includes eject and quantization controls. **Q** enables timing quantization. **SYNC** follows the tempo master, and **MASTER** selects the tempo leader. A quantized start may show **QUEUED**. Press it again to cancel the pending start.
- Use an empty hot cue slot to set a cue and an occupied slot to trigger it. Ctrl replaces it and Shift deletes it. Shift and the deck's **CUE** set its main cue.
- **4 BEAT** catches a four-beat loop and becomes **1/2** while looping. Use **x2** to double the loop. **EXIT** leaves the loop. **RELOOP** becomes available after the first loop and recalls its boundaries. The **Loops** tab still has additional lengths and adjustments. **J-** and **J+** use the selected beat jump length. Jumping with a loop active moves the loop and playhead together.
- BPM, the Camelot key, and time remaining / total duration sit beside **SYNC** and **MASTER**. Time is shown in minutes and seconds. Hold the nudge **− / +** buttons beside the tempo slider to bend playback temporarily. Hold Shift for a finer bend.
- Click the range beside a deck's pitch fader to cycle 6%, 10%, 16% and Wide. **RESET** temporarily returns to the original tempo. Tap it again or move the fader to exit reset.
- Mixer channels have **CUE** above the channel name, with **LOW / MID / HI** ordered from left to right. The inner ring on **LEVEL** shows the signal before the knob, so it stays active at zero when audio is coming in. The adjacent meter shows the level after the knob. Channel level and local master start at unity. Use trim to balance different track levels. Double-click a knob for its normal setting. Assign decks **Left**, **Thru** or **Right** for crossfading. **Thru** bypasses the crossfader.
- Open **FX** to choose Sound Color or Beat FX, select a channel or master, and set the beat length, time and depth. **AUTO** follows a deck's tempo. Use **TAP** for manual tempo.

## MIDI and controllers

1. Open **Settings → MIDI**, choose **REFRESH**, select an input and choose **CONNECT**. Connect each device separately. The status line shows the selected input and its CDJ deck assignments. Older mappings with no assigned input use the first connected device.
2. Choose **PICK ON SCREEN** and click a highlighted control. Press a hardware button or move a knob to learn it. Use **LEARN SHIFT** first for a chord. Escape closes the picker. You can open **FX** while picking a target.
3. On each connected player input, choose the **CDJ-3000 / Deck A** through **CDJ-3000 / Deck D** preset for the intended deck, choose the MIDI channel, and select **ADD PRESET**. Choose the **DJM-A9** preset on the mixer input and add it the same way. On a mapped CDJ, hold **TRACK FILTER** and press **Hot Cue A–D** to assign the player to that deck. If another player already controls the destination, their assignments swap.
4. To learn a clickable loop encoder, map its turn to the loop-length selector in a relative mode, then map its press to **AUTO LOOP**. Relative encoders can also control beat jump length and library browsing.

**Reconnect on launch** remembers explicitly connected inputs with stable system identifiers. A missing device stays listed with its saved assignments until it returns or you choose **CANCEL RECONNECT**. Unplugging releases held controls on that input. After learning or reconnecting an absolute pitch, mixer, FX depth/time, Color FX parameter, or headphone knob mapping, move the hardware control through the app's current value. The next movement takes control. Relative encoders respond immediately.

To share a controller setup, select the connected controller and choose **EXPORT → Share selected controller**. On the other computer, connect and select the destination input, then choose **IMPORT** and the shared JSON file. The preset retains channels, deck targets, and modifier bindings and omits the original input ID. Existing mappings stay in place. OpenBooth reports conflicts before applying the preset. **Export complete booth mappings** still saves the whole setup.

For troubleshooting, open **MIDI MONITOR**, select **START CAPTURE**, move the control, then select **STOP CAPTURE**. **COPY CAPTURE** copies the JSON report to the clipboard, including timestamped packets for note on, note off, control change and pitch bend, device labels, queue drops, and whether the capture limit was reached. An Inpulse 500 starter profile is also available in the MIDI panel.

## Shared booth

Open **Settings → Room** and enter your DJ name. Pause decks and clear queued actions before hosting or joining. Share the room code privately. The Room panel shows whether transport uses a direct connection, relay, or both. If it reports a version mismatch, use matching OpenBooth versions.

Each booth renders audio locally. The room shares track preparation and performance state. Headphone CUE and local output level stay local. On a signaling interruption, OpenBooth tries to reconnect while local playback continues. If the networking helper stops, use **Back to Solo**. Loaded tracks and an active local recording can stay in place.

A self-hosted room endpoint can be set under **Self-hosted service**. Use the [separate-network guide](docs/MIXED-OS-ROOM-ACCEPTANCE.md) for the packaged Windows rehearsal.

## Recording and recovery

- **REC** records the stereo programme to WAV, including mixer and FX. Private headphone CUE and local master output level stay out of the take. **STOP REC**, disabling audio or closing OpenBooth normally finalizes the file.
- While the file is opening, **CANCEL REC** stops the take before it captures audio. An empty WAV may remain if the file was already opened.
- Open **Settings → Recording and takes** to see recording status, show the saved file, or choose the folder for future takes. The default is **Documents/Syzygy Recordings**.
- **Take saved** confirms OpenBooth could read the finalized WAV header and verify its file length. A missing or damaged file appears as **Incomplete take** with the intended path.
- After an interruption, use **Settings → Recording and takes → Recover WAV** and select the stopped recording. OpenBooth saves a separate copy when the header and available audio disagree. It preserves the original. **Recovered partial WAV** means a consistent header declared frames that were missing from disk.

## Performance and preview status

**Settings → Performance** shows process CPU and memory, audio buffers, room clock and transfer information, and waveform paint timing. Paint timing measures the waveform work. **Reduce moving waveform detail** lightens the scrolling display while keeping the overview, beatgrid and cue markers. **Export 8s deck preview** in **Performance** writes a raw stereo Float32 diagnostic. Use **REC** for an ordinary WAV.

Read the bundled preview notes for this ZIP's validation status. Follow the [booth acceptance guide](docs/BOOTH-ACCEPTANCE.md) for physical devices and listening, and use the [room rehearsal guide](docs/MIXED-OS-ROOM-ACCEPTANCE.md) from two endpoints to verify separate networks. Current macOS acceptance is pending. OpenBooth is in pre-1.0 development.
