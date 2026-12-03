# Attended booth acceptance

Use the same candidate on every test PC. Keep an earlier working preview available. Test from a fresh profile with familiar tracks or copies of a prepared USB library. Start with playback and headphone levels down, then bring them up as needed. Use a quiet booth and record the exact package or app revision, OS, audio driver, and connected equipment.

For an isolated Windows profile, open PowerShell in the extracted folder and launch the preview once this way. Reuse the same PowerShell session to test settings after relaunch.

```powershell
$env:SYZYGY_NATIVE_PREVIEW_HOME = Join-Path $env:TEMP ("SyzygyBooth-" + [guid]::NewGuid())
& '.\Syzygy Native Preview.exe'
```

## Solo and controller pass

1. In **AUDIO**, select the intended device. With **Stereo output**, load a track and press PLAY. Verify the correct output, pause and resume, then choose **Disable audio** and reopen it from PLAY. If the booth exposes at least four output channels, repeat with **Speakers 1-2 / headphones 3-4**.
2. In **MIDI**, connect each player and mixer separately. Verify that each player's PLAY, held CUE, tempo, jog touch and direction affect the intended deck. Test **PICK ON SCREEN** with a spare mapping, then reopen the app and verify the mapping still works. For each player, choose the matching **CDJ-3000 / Deck A**, **Deck B**, **Deck C**, or **Deck D** preset and use **ADD PRESET** with its MIDI channel. Add the **DJM-A9** preset to the mixer input the same way. On a mapped CDJ, hold **TRACK FILTER** and press **Hot Cue A–D** to assign the destination; if another player already controls that deck, the players' assignments swap. Confirm the new routing and match the physical pitch fader before moving the destination tempo.
3. On a prepared track, verify the waveform, beatgrid and existing cues. Try a quantized hot cue, a fractional loop, a beat jump, and one temporary grid edit. Undo the edit or use a disposable profile.
4. While a test track plays at a comfortable level, try trim, EQ, channel level, crossfader assignment and one Beat FX. Verify the intended channel changes and listen for discontinuities. Disconnect and reconnect one controller at a time. Confirm a held CUE or scratch releases on disconnect, and that automatic reconnect does not jump the channel or master to the physical position before pickup.

## Private CUE and recording

1. Start a take with deck A audible in programme. Load and play a distinct track on deck B with its channel level at zero.
2. Turn on deck B's **mixer CUE** and set the headphone blend toward CUE. Confirm B is audible in headphones and absent from the speakers. Listen again with CUE off. In stereo-only mode, record this test as skipped.
3. Stop the take. Open the saved WAV from **TAKE**. Check that deck A is audible throughout, the B track is absent, and the file opens through its end. Note the take status and any interruptions.

## Separate networks and platform coverage

Follow the [room-code rehearsal](MIXED-OS-ROOM-ACCEPTANCE.md) from two endpoints on genuinely separate networks. Record the carrier observed for transfer and after reconnect. Then repeat the listening portions with attended audio on each endpoint. Note drift, skips, interruptions, slow transfers, and any unexpected changes after host handoff.

For macOS, record Apple Silicon or Intel, the exact app bundle used, and which hardware routes were exercised. Keep hosted software results and physical results separate. If a route or device is unavailable, record the reason.

Report the package revision, endpoint setup, step that failed, and the visible message. Keep room codes, local profile files, and music out of public reports.

