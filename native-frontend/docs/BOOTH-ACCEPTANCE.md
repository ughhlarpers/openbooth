# Attended booth acceptance

Use the same candidate on every test PC. Keep an earlier working preview available. Test from a fresh profile with familiar tracks or copies of a prepared USB library. Start with playback and headphone levels down, then bring them up as needed. Use a quiet booth and record the exact package or app revision, OS, audio driver, and connected equipment.

On Windows, open PowerShell in the extracted folder. Record the build and launch with a fresh profile. Reuse the same PowerShell window to test settings after relaunch.

```powershell
$build = Get-Content -LiteralPath '.\build-evidence.json' -Raw | ConvertFrom-Json
$os = Get-CimInstance Win32_OperatingSystem
[pscustomobject]@{
    SourceCommit = $build.sourceCommit
    ExeSHA256 = (Get-FileHash -LiteralPath '.\OpenBooth.exe').Hash
    WindowsVersion = $os.Version
    WindowsBuild = $os.BuildNumber
} | ConvertTo-Json
$env:SYZYGY_NATIVE_PREVIEW_HOME = Join-Path $env:TEMP ("SyzygyBooth-" + [guid]::NewGuid())
& '.\OpenBooth.exe'
```

## Solo and controller pass

1. In **Settings → Audio**, select the intended device. Auto prefers **Speakers 1-2 / headphones 3-4** when available, with stereo playback on two-channel outputs. Load a track and press **PLAY**. Verify the correct output, pause and resume, then choose **Disable audio** and reopen from **PLAY**. Record the **Audio ready** device name, sample rate and output channel count. If the driver exposes four or more output channels, repeat with **Speakers 1-2 / headphones 3-4**.
2. On Windows, check that each CDJ and the DJM-A9 appears in Device Manager. In **MIDI**, choose **REFRESH**, select an input, and choose **CONNECT**. Check each input separately. If a connected device sends no usable control, use **MIDI MONITOR → START CAPTURE**, move one control, then **STOP CAPTURE**. Record whether packets appeared for that input. **COPY CAPTURE** provides a short JSON report if needed.
3. Choose a **CDJ-3000 / Deck A** through **CDJ-3000 / Deck D** preset on each player input. Set its MIDI channel and choose **ADD PRESET**. Add the **DJM-A9** preset on the mixer input. Verify PLAY, held CUE, tempo and jog direction on the intended decks. Test **PICK ON SCREEN** with a spare mapping and reopen OpenBooth to verify it persists. On a mapped CDJ, hold **TRACK FILTER** and press **Hot Cue A–D** to assign the player. If the destination is occupied, the two players' assignments swap. Confirm the destination and move the physical tempo fader through the app value before testing its response.
4. Use **LIBRARY** at the bottom center to load a prepared track. Verify the waveform, beatgrid and existing cues. Zoom the main waveform and seek with the overview. Try a quantized hot cue, a fractional loop, a beat jump, and one temporary grid edit. Undo the edit or use a disposable profile.
5. While a test track plays, try trim, EQ, channel level, crossfader assignment and one Beat FX. Check those software controls and any hardware mappings used to drive them. Disconnect and reconnect one controller at a time. Verify held CUE or scratch releases, then verify pickup before pitch or mixer values move.

## Private CUE and recording

1. Start a take with deck A audible in programme. Load and play a distinct track on deck B with its channel level at zero.
2. Turn on deck B's **mixer CUE** and set **CUE / MIX** toward CUE. Confirm B is audible in headphones and absent from the speakers. Listen again with CUE off. In stereo-only mode, record private CUE as skipped and continue the programme recording check.
3. Select **STOP REC** and check the take status in **Settings → Recording and takes**. Listen to the saved WAV through its end. Deck A should be audible throughout, with no B track in the recording. Record any interruption.

## Separate networks and platform coverage

Follow the [room-code rehearsal](MIXED-OS-ROOM-ACCEPTANCE.md) from two endpoints on genuinely separate networks. Record the carrier observed for transfer and after reconnect. Then repeat the listening portions with attended audio on each endpoint. Note drift, skips, interruptions, slow transfers, and any unexpected changes after host handoff.

For macOS, record Apple Silicon or Intel, the exact app bundle used, and which hardware routes were exercised. Keep hosted software results and physical results separate. If a route or device is unavailable, record the reason.

Report the build fingerprint, controller models and firmware, the audio driver or endpoint, and a result for each check. Record an exact message or symptom for failures and a reason for skips. Separate device detection, captured MIDI input, deck assignment and pickup, audio routing, and recording in the report. Keep room codes, local profile files and music out of public reports.

