# Syzygy Native Preview for Windows

Extract the entire Windows ZIP before launching Syzygy Native Preview.exe. The development bundle contains the native desktop, local library and analysis workers, and shared-booth networking. See the checkpoint report included in the ZIP for the engine variant, test results and outstanding acceptance checks.

Open **PERF** and enable **Reduce moving waveform detail** to lighten the scrolling main waveform. Paused waveforms, track overviews, beat grids and cue markers keep their full detail. Syzygy remembers the setting locally.

For a two-PC network rehearsal, follow the [included room acceptance guide](docs/MIXED-OS-ROOM-ACCEPTANCE.md). The Windows source-engine ZIP includes the probe script used in that guide.

In the source-engine preview, **PERF** also offers **Export 8s deck preview**, which writes a raw stereo Float32 file to Documents/Syzygy Native Renders. Use **REC** for a live programme recording and **TAKE** to find the saved WAV.

## Deck controls

Play, Cue, Loop, File, Browse and Grid stay in the main control row. The deck control selector switches the row below between Hot cues, Loops, Beat jump and Options. Eject and quantization are in Options. The selector also works while choosing a MIDI Learn target.

While picking a MIDI Learn target, click **FX** to reveal its controls without leaving the picker. In the **Beat jump** row, the length selector can be mapped to a relative encoder. Turning the encoder changes the size of the next jump.

Use LIBRARY to open or close the browser and make more room for the decks. At shorter window heights, opening Grid gives the edited deck more waveform space.

If the local room helper stops, the Room panel shows the failure. Use **Back to Solo** to keep the loaded decks and recording, then open a new room when the decks are paused.

If the signaling connection stops responding, Syzygy reconnects to the same room while the local audio engine continues playing. The Room panel shows the connection status.

If the DJ who loaded a track has left, late joiners ask the connected booths for the same audio and analysis revision. A booth with a completed copy can supply them.

Offline Solo grid edits take effect as you make them. Reloading the same audio uses the latest grid while Syzygy saves it in the background. These edits are stored in the Syzygy profile.

When another DJ's grid edit reaches your booth during a waveform drag, your next movement continues from the updated grid.

For tracks without a prepared beatgrid, Syzygy analyzes timing in the background. If two stable sections disagree on tempo, Syzygy keeps the waveform and offers manual grid editing.

Use the large LEVEL knob at the top of a mixer channel to set its level. Double-click for full level. Existing channel fader MIDI mappings operate the same level control.

## Tempo range and reset

Click the range beside a deck's pitch fader to cycle 6%, 10%, 16% and Wide. The same control can be learned or used from the CDJ preset. The fader retains its relative position as you change range. Tap RESET to use the original tempo, then tap again to restore the fader rate. Moving the fader also ends reset. Scroll adjusts 0.1 BPM, or 0.01 BPM with Shift. In a shared booth both DJs hear the same effective tempo. The range and reset buttons describe how your local fader behaves.

## M4A playback and transfer

Windows loads AAC audio in `.m4a` files through Media Foundation. When you load one in a room, Syzygy prepares a temporary lossless WAV on the loading computer and transfers it using the usual room track path. The receiving DJ uses the same audio samples and timing without an AAC decoder. WAV copies must fit the existing 512 MiB transfer limit.

Paused M4A tracks already loaded in Offline Solo can stay on their decks when opening a room. Room entry prepares copies in the background. Use Cancel in the Room panel to stay in Solo. On Windows without Media Foundation, M4A preparation reports the missing dependency. Standard WAV, MP3, FLAC, AIFF and Ogg loads use their usual path.

Source-engine decks accept sample rates from 8 to 192 kHz. A file that falls outside the renderer's format or per-track size limits is rejected before replacing the loaded track.

## Beat loops

Click the beat-length button next to LOOP to choose a fixed length from 1/16 to 32 beats, including triplets and dotted lengths. Choosing a length starts a loop or resizes the active one while keeping its start. The CDJ-3000's 4 and 8 buttons start those lengths when idle, then halve or double the active loop. EXIT and RELOOP keep the last loop boundaries.

With quantization enabled, fixed fractional loops catch at the preceding subdivision of their chosen length, including 1/16 beat.

In **Loops**, **AUTO LOOP** catches a fresh loop at the playhead with the selected length and quantization. Click it again to exit. To learn a clickable encoder, use **Pick on Screen**, select the beat-length button, and turn the encoder. Then pick **AUTO LOOP** and press the encoder. Turning the mapped encoder selects the size while idle and resizes an active loop in place.

## Beat jumps

Use J- or J+ with the selected length to jump backward or forward. Fixed jump controls on a CDJ use their own length, from 1/2 to 64 beats. In MIDI Learn you can also select a specific forward or backward length. Jumping while a loop is running moves both boundaries and the playhead together through the booth transport.

## Multiple MIDI inputs

Changing a controller's deck bank releases held controls whose deck assignment changes. Controls on the other side and on fixed-assignment players stay active until you release them.

Adding a preset extends the saved profile and keeps existing held controls active. Importing a whole profile replaces the mappings and releases held controls.

In MIDI, choose Refresh, select each device in turn, and choose Connect. To learn a control, select its input, pick the on-screen control, and move the physical control. With two identical players, identify each entry by learning a control and checking the intended deck. The profile saves the selected input with each newly learned mapping. Existing mappings without an assigned input use the first device connected in the MIDI panel. Connect that device first if you still use those mappings. For controllers with a starter profile, connect and select the controller before adding its mappings.

Enable **Reconnect on launch** in MIDI to remember explicitly connected devices that have stable system IDs. Syzygy attempts to reopen them when it starts. A missing device stays listed until it returns or you choose **Cancel Reconnect**. Choose **Disconnect** to remove a connected device from the remembered list. The original default input for older mappings remains assigned even if another device comes online first.

## CDJ-3000 and DJM-A9 presets

During a session, Syzygy can reconnect a previously connected MIDI input when the operating system reports the same stable identifier. Unplugging releases held controls on that input. When it reconnects automatically, move the physical pitch, channel knob, master level or crossfader through the app's current position to take control. Use **Cancel Reconnect** in MIDI to stop waiting for it. If the device returns with a different identifier, connect it manually and relearn or reinstall its mappings for that input.

Connect each device in MIDI. Select the CDJ port, the deck you want it to control, and its MIDI channel, then choose Add Preset. Repeat for the second CDJ, then select the mixer port and the DJM-A9 preset. The default is MIDI channel 1. After installing the preset, hold TRACK FILTER and press Hot Cue A–D to assign that player to a deck. If another CDJ is on the requested deck, the players swap assignments. The shortcut saves the new routes and leaves manual mappings in place. With an older preset, choose Add Preset again on the original player and its current deck to add these shortcuts. Existing manual assignments take precedence when a preset is installed. The presets are for MIDI input in software control mode. For the DJM-A9, enable MIDI on the mixer and use Toggle for its MIDI button type. The CUE A buttons select the private monitor channels when using a compatible output with private CUE enabled.

## Capture MIDI input

In MIDI, connect the input, open MIDI Monitor and start a capture. Move the control once and stop. Copy Capture copies the report, and you can select and copy the displayed text if the clipboard is busy. The capture includes the raw bytes for note on/off, control change and pitch bend, with relative timing and a separate label for each input port. Capture is limited to 512 messages. Mapped controls remain active.

## Hercules DJControl Inpulse 500

In MIDI, choose **Refresh**, select and connect the controller, then choose **Add Inpulse 500**. The starter profile adds missing assignments and preserves your existing mappings. With deck banks enabled, **Shift + Vinyl** switches the left side between A and C and the right side between B and D. In Hot Cue mode, pads 1 through 8 operate cues A through H. Turn the loop encoder to choose the length, press it to catch a loop, and press it again to exit. PFL selects your local headphone CUE. The profile handles MIDI input. Physical controller response and LED feedback have separate acceptance checks.

Use Enter in the library search field to focus the results. Use Up and Down to select a track and Enter to load it into the selected deck. In MIDI Learn, open Library and select the track table to map a relative browse encoder, then map **Load Selected** to the encoder press or a button. You can also map a deck's **Browse** button to open the library with that deck selected. A playing deck is protected.

In a room, a new library selection supersedes a file still preparing to replace that deck. The loaded track stays in place while the selected file is resolved and prepared.

Open LIBRARY to choose an installed collection or USB export. LOCATE selects master.db if automatic discovery misses a relocated collection. Collection reads use the existing read-only parser in a separate process; source databases, playlists, audio and analysis files are never overwritten. While the library is visible, background file stamps check for database/WAL changes every three seconds. Hidden libraries stop that timer; unchanged collections are not reread. A changed catalogue preserves selection by stable track identity, and a deleted selected track clears the selection. If a selected collection with cached tracks goes offline, REFRESH keeps its rows available while the library waits for the source to return. Refresh affects browser rows only: reload explicitly to use newer preparation. Shared decks retain the room's authoritative analysis and active cue bank. Unsupported/missing preparation falls back to the existing native analysis pipeline. OneLibrary-only USB exports are detected alongside legacy USB and installed collections. Playlists, track metadata and prepared analysis stay read-only. USB drives with both formats continue using the legacy export.

For tracks without prepared timing, automatic analysis can create a variable grid when it finds two stable tempos and a well-supported transition between them. If the transition is uncertain, Syzygy keeps the waveform and leaves timing for manual editing. The room shares the loading DJ's resulting beat map.

Load a track and press PLAY: the chosen native output opens and waits for buffering. In a room, click Enable audio in AUDIO to listen to the existing room timeline without starting a deck. The source engine uses the device callback's render clock for shared transport; software-only timing tests do not measure speaker latency. PLAY again, CUE/seek, unload/replacement or explicit audio Stop cancels a pending start. Existing shared playback is followed without publishing a stale replacement PLAY. Use AUDIO to choose the device/listening setup, refresh devices or explicitly enable/disable local audio. Device changes lock while the output opens or runs. Private headphone CUE needs at least four output channels. Closing this panel stops its polling and leaves playback/recording running. Master/CUE controls remain in the performance view.

Syzygy remembers the output device and listening setup in its local profile. Opening AUDIO with playback disabled refreshes the device list. If the chosen device is missing, connect it and reopen AUDIO or use Refresh devices. Choosing Default system output follows the operating system's current default.

Stopping local audio ends a held transport CUE locally. Press PLAY to reopen the output. A queued room launch keeps its original time when you reopen audio.

## Crossfader

Source-engine previews put X-FADER along the bottom of the booth. Set each deck to Left, Thru or Right. Thru is the default and keeps that deck independent of the crossfader. Choose Sharp, Medium or Smooth beside the slider. The crossfader changes the programme and Beat FX sends while keeping the private CUE tap pre-fader. MIDI Learn can highlight the slider, curve and assignments. Reapply the DJM-A9 preset to add its six crossfader controls without replacing custom mappings. In a room the controls are available when all connected clients support them. An older client keeps the room compatible with the crossfader bypassed.

Historical Audio checkpoint 0.9.7: all 19 targeted regression groups pass on its executable in a verified resumed run after enforcing the intended cross-client test input order; includes native programme samples/alignment, Audio-panel lifecycle, Q/MIDI, cursors, transport, 80 exact waveform images and 14 native audio goldens. Older 55-group results apply to their own prior build. Tests use isolated Windows profiles and muted outputs, not listening or WAN/hardware acceptance.

Q offers fractions, one beat, one bar and four bars. Its division and enabled state are one shared per-deck value, retained through snapshots/recovery and local preference reload. MIDI Learn supports the Q toggle and a relative-encoder division selector. Timed hot cues/seeks use the chosen division; beat jumps retain the original fractional-or-one-beat rule. Ordinary PLAY and already queued actions keep their existing timing. Musical transport and loop placement share a bounded two-minute future acceptance window; this is a ceiling, not an added delay. Local settings writes debounce and stop when inactive. Engine, clock and servo remain unchanged.

Both DJs need matching native capability syncui-18; service protocol stays 21. Programme audio renders locally. Controls and encoded track transfers prefer native direct data channels, with the authenticated application relay as fallback. Current and historical validation scopes and delivery details are in the progress report. Foreground presentation, native P2P across separate networks, macOS/hardware and other 1.0 gates remain open.

The following cancellation notes describe the preserved earlier checkpoint:

Both DJs must use matching native builds supporting syncui-16. Service protocol stays 21. PLAY on a QUEUED deck, or an explicit pause with pending transports, now retires known queued actions across authors. Delayed replays and reconnects cannot restore them, and a restarted author can issue fresh controls. Current loop state is preserved; independent geometry-only edits retain their own ordering. The preserved cancellation ZIP does not contain the newer timed hot-cue/seek/beat-jump bindings described above. The native engine, clock and servo are unchanged. See the consolidated progress report for the 39-group regression and actual two-stage cancellation/silence evidence.

Waveforms retain the existing weighted samples, colors and live grid/cue/loop overlays. Their base layers now use bounded physical-resolution rasters: the overview is reused, and the main view rebuilds when its time window changes. Track replacement/unload invalidates the cache. A quiet same-PC four-deck A/B sample reduced GUI CPU from about 25% to 3% of host capacity; foreground presentation/smoothness remains unverified because Windows kept that test window in the background. All 80 image comparisons are exact on the tested software targets. See the consolidated progress report for scope and limitations.

PERF opens lightweight Windows process CPU/private committed RAM, per-process working sets, audio-buffer information, network round trips/clock jitter and waveform paint/UI callback counters. Resource sampling and waveform instrumentation stop when the window closes. GPU usage and end-to-end output latency remain unavailable; configured audio buffers are not a latency measurement. Idle or hidden waveforms do not claim presented FPS. Have a bug? Copy report exports a bounded report without room codes, member names, track paths or musical journals; selectable report text is the clipboard fallback. macOS process counters are not implemented. Current five-minute audio-off idle sample: about 128 MiB private commit and 0.043% mean CPU in the final 30 seconds on the 12-logical-processor Windows test host. This is a native baseline, not a controlled comparison with earlier builds. Four-deck smooth frame delivery remains open. See the consolidated progress report for evidence and limits.

ROOM now exposes Host/Join/Leave, DJ name, room code, Copy code, connection/member status and an expandable self-hosted endpoint. Default service: https://rooms.alexspi.nz; SYZYGY_ROOM_SERVICE_URL can override it. Hosting creates a room on that service, not a server on the DJ's PC. Native traffic prefers encrypted direct data channels and falls back to the authenticated application relay; music renders and records locally. The panel reports the current connection path. Direct transport is locally verified; separate-network acceptance is pending. Participants need matching native capability syncui-18 and service protocol 21. Ordinary launch remains Offline Solo and opens no room helper.

Four-DJ local acceptance now passes with four native booths, concurrent four-deck transfers, shared edits, reconnect, host succession and a replacement fourth DJ. The service must be configured with MAX_PEERS=4; default capacity remains two and the public endpoint has not received this change. See the progress report for actual same-PC measurements and remaining WAN/DAC/headphone/hardware/Mac limits.

Pause decks and cancel queued actions before Host/Join. Host imports Solo SYNC/master and prepared cue/loop state. Leave retains decoded tracks, current/pending playback, mixer/FX, cue/grid state, local monitoring values and ongoing recording. Release held platter/programme CUE first; Leave also requires a usable shared clock while audio runs. Forced detach during remote held input is not implemented. Name/service/stable peer identity persist locally; room codes and capability secrets are not saved in preferences. Closing the Room popup stops its polling.

Remote presence uses small cyan/gold/pink arrows, DJ names and a small pressed marker. Positions persist while stationary and disappear on departure. Control-relative positions adapt to different window sizes; background locations use normalized window coordinates. Cursor updates are transient, capped at 20 sends/second by the view, with a one-second stationary refresh, and do not enter musical state, snapshots or author sequences. No custom cursor files or animation uploads are included. An offline view runs no presence timer.

This is the working C++/JUCE migration candidate, without Electron, Chromium or a WebView. The full r45 application remains the functional reference for shared-booth behavior and features not yet bound to this frontend.

SYNC matches tempo and aligns a playing deck to the selected master. Enable it on a paused deck before PLAY for an aligned start. MASTER selects the tempo leader; ordinary play/pause also selects a usable leader automatically. Manual pitch disables that deck's SYNC. A boundary start may briefly show QUEUED; press it again to cancel. Shared cold track transfers now reassemble reordered lane packets within bounded windows and pace aggregate upload below the service rate limit. Protocol remains 21; current native peers must match capability syncui-18.

Current validation and exact limits: docs/NATIVE-1.0-PROGRESS.md (also packaged). Local transitions/control regressions and 14 exact audio comparisons pass. Two real public HTTPS/WSS workflows pass on one Windows PC, including Room buttons, transfers, musical controls, reconnect and succession. Separate networks, independent DACs, physical MIDI/CUE/listening and native macOS remain unverified. Custom cursor files/animations are excluded; compact remote pointers remain.

## Use

Extract the portable ZIP and keep its files together. Launch Syzygy Native Preview.exe; the window identifies the current development build. Open **LIBRARY** to find tracks. Drag a row onto a paused deck, double-click to load into the selected deck, or use **FILE** on the deck. Prepared Rekordbox grids, waveforms and hot cues are reused. A playing deck rejects replacement. Open ROOM, enter your DJ name and Host room, or enter another DJ's ten-character code and Join room.

Open **AUDIO** to refresh and choose an output while audio is stopped. Use **Refresh devices** to update the list while the panel is open. Press **PLAY** on a loaded deck to open the output and start playback, or choose **Enable audio** in a room to follow existing playback. **Stop Audio** stops this application's output.

Mixer channel strips have HI/MID/LOW EQ, TRIM, COLOR and a LEVEL knob. Double-click EQ, trim or color for neutral. Double-click LEVEL for full level. Master changes local output level. The master meter estimates output from the programme peak and master level.

For a single output exposing at least four channels, choose **Speakers 1-2 / headphones 3-4** before enabling audio. Mixer CUE selects pre-fader channels. CUE LEVEL adjusts phones and CUE/MIX blends selected channels with the programme. Choose **Stereo output** for playback through a stereo device. See [booth acceptance](docs/BOOTH-ACCEPTANCE.md) to verify physical headphone separation.

FX opens a compact panel above the decks: 17 native effects, fractional beat lengths, channel A-D or master assignment, HI/MID/LOW selection, TIME/DEPTH, AUTO tempo from a selected deck, manual BPM and TAP. Wheel up over the effect name advances and wheel down returns. FX ON flashes while enabled. Assignment uses the preserved native graph and 8 ms smoothing. These are immediate local controls; shared launch quantization is not bound. AUTO follows the selected deck's active beat interval and playback rate, including imported variable-tempo grids. TAP and manual BPM use their own clock. On small four-deck windows, opening both FX and GRID temporarily collapses the library to keep waveforms visible; LIBRARY reopens it and closes FX. Closing FX/GRID restores the library.

MIDI opens native mapping settings. REFRESH lists inputs; CONNECT opens the selected controller. PICK ON SCREEN highlights mappable controls: click one, then press/move your physical input to learn it. That first input is consumed by Learn. Escape cancels the picker. LEARN SHIFT sets a held modifier; NO SHIFT clears it for subsequent learning. Choose button/trigger/absolute/CC14 or relative encoder format, Reverse input and encoder scale. For CC14, learn MSB controller 0-31 (LSB is +32). Layered routing makes left/right controls address A/C and B/D; assign deck bank buttons through the target list. Import/export supports the existing schema for implemented targets; unsupported targets reject the import without changing your profile. You can connect multiple MIDI inputs and assign mappings to each port. The monitor reports incoming MIDI. Jog mapping supports side/top/touch, centred speed, relative encodings and wrapped 14-bit position. If a touch input is mapped, an untouched top routes to side bend. Physical jog scale/feel requires attended setup. Disconnect/overflow releases held controls. Physical controller acceptance is still pending.

GRID opens inline edits that update immediately during playback. Edit valid BPM, -/+ GRID (1 ms; Shift 0.1 ms), BEAT 1 HERE, half/double, undo/reset. Variable beat arrays require explicit CONSTANT conversion before scaling. Local overrides persist by audio identity and never modify USB/Rekordbox. On smaller windows the library shrinks while editing to keep all four waveforms visible. The compact deck view hides the redundant position slider; overview seeking remains available; main-waveform dragging scratches, or edits the grid while GRID is open. 1 DECK opens the larger view with the position slider.

CUE inside a deck is transport cue; Shift-CUE sets its point. Central mixer CUE is headphone monitoring. Hot cues: empty slot creates, occupied triggers, Ctrl replaces, Shift deletes. GRID SNAP snaps cue creation and loop starts, not the original shared launch scheduler. Loops support auto-loop, manual IN/OUT, half/double, exit and retained RELOOP. Click active IN/OUT to adjust that boundary using waveform drag or jog. J-/J+ jump by the selected beat length and follow variable grids. The -/+ buttons nudge smoothly; Shift gives a fine bend. VINYL controls top-touch scratching versus bend. Main waveform drag uses native jog; Shift-drag is fine. Release/Escape/focus loss ends the gesture.

When a requested beat loop would extend past the end of the track, Syzygy shows a message and keeps the current loop. On a variable grid, cue snapping uses a valid subdivision on the track and a recalled hot loop retains its measured length in beats.

REC records the actual programme to stereo Float32 WAV under Documents/Syzygy Recordings, including live mixer and Beat FX. It excludes local master volume and private CUE. STOP REC, STOP AUDIO and normal app closure finalize the file. Opening/writing/finalization happen on background workers. TAKE shows the current or most recent take, keeps warnings visible after you do something else in the booth, and can reveal a saved or partial file. Existing destinations are rejected. The former EXPORT TEST toolbar action remains a finite CLI diagnostic.

In **TAKE**, choose **Change folder** to save future takes elsewhere. **Use default** restores the Documents location. The folder choice is saved locally. If the destination cannot be opened, the panel reports the error and playback continues.


If Syzygy closed unexpectedly during a take, open **TAKE**, choose **Recover WAV**, and select the stopped Syzygy recording. Syzygy saves a separate recovered WAV next to the original when the header and complete stereo frames on disk disagree. The copy can only include complete audio frames that reached disk. If the WAV header declares more audio than is present, the Recording panel shows how many of those frames are missing.
## Scope and dependencies

- Source-engine previews compile the mixer and deck engine into the application and use JUCE audio device output. The compatibility preview uses a separate hash-pinned engine. Check `engineMode` in the package build manifest.
- Self-contained Library/ parser/analysis inputs and Resources/ icon; native build needs no browser-app source tree. Background decode, analysis/cache and USB adapters; Node is a temporary adapter/analysis dependency, not a browser renderer. Full-file preparation still precedes readiness.
- Legacy export.pdb/DAT/EXT/2EX browsing and preparation. Installed collection reading is now bound through the background collection helper; OneLibrary-only USB exports use the background worker and built-in Node SQLite.
- Default profile: application-data/SyzygyNativePreview; SYZYGY_NATIVE_PREVIEW_HOME overrides the isolated cache parent. Decoded PCM is temporary. Analysis, grids and Solo hot-cue edits persist in the Syzygy profile. Cue edits and deletions apply to copies of the same audio file by content hash. Unedited slots still use the library's cues. When you load your track or carry it into a room as host, the room starts with the resulting cues. Further room edits stay in the active room and recover through reconnect or host succession. The library is read-only.
- Shared decks/mixer/cues/loops/jog/SYNC/grid/FX now use the normal Room workflow. Complete preferences, native direct connectivity across separate networks, HID/bridge, native macOS process support and further 1.0 gates remain pending. Shared launch quantization and local native direct-peer acceptance are implemented. This is not full migration parity.
- Real native mixer/transport tests use gated silent output; physical private CUE, listening quality and live latency remain attended gates. r2.1 audible output was confirmed by the user.

## Build and tests

Build from the repository root with JUCE 8.0.12, VS2022 C++ tools and CMake. Use `--source-only` for the compiled-in engine, or `--engine <verified executable>` for a compatibility build with the maintainer's identity policy.

    python native-frontend/tools/build.py --source-only --juce <JUCE checkout> --node <Node executable> --build builds/windows-preview

Supply `--redist` with the VC143 x64 CRT directory to bundle the app-local runtime, including the C++ atomic-wait DLL. To make a release archive, build with the maintainer's identity policy and use the same policy when running `native-frontend/tools/package.py`. The build manifest lists each runtime file and its SHA-256.

Build and packaging enforce the separate development-only source identity policy at provenance/product-identity-policy.json. Native product text and filenames must pass before compilation; packaging repeats the scan and requires matching policy evidence. The policy and historical reference trees are not shipped. Binary contents are excluded from this text check; the hash-pinned engine still requires separate binary identity cleanup before a complete branding claim.

Current integration state and limits: docs/NATIVE-1.0-PROGRESS.md; local deck evidence: docs/NATIVE-DECKS-R7.md. Tests: gesture-acceptance.py (eight gesture unit cases, component interactions, fifteen MIDI cases and real native stereo timeline/audio; pitch deviations return PARTIAL), recording-acceptance.py (actual recorded audio, recorder failure tests and simulated lifecycle/boundaries), fx-acceptance.py (20 live FX captures, simulated controls, 24 layouts), mixer-acceptance.py (real native graph plus explicitly simulated CUE commands), single-deck-acceptance.py, acceptance.py, check-waveform.cjs, check-guards.py and native --mixer-layout-test / --engine-goldens / --muted-live-test. See the report for exact runs; do not infer physical tests from simulated output.

Known audio-quality gates: stationary scratch can retain DC despite zero AC; an intermittent stereo Master Tempo test deviation remains open. The engine stays hash-pinned. See the current report for passing and failing measurements.

## Historical development notes

The notes below retain earlier acceptance milestones and superseded limitations. Current Room workflow and verification are described above and in the packaged progress report.

Network development beyond the r9 delivery: the explicit --shared-mixer-probe interface also accepts sharedTracks=true. Actual native clients automatically transfer verified audio/analysis, decode/upload in the background, reuse shared prepared/native metadata, and share transport, paused seek, pitch and imported cue targets. The loading DJ's effective metadata is authoritative for that deck; loading the same active audio from another personal library retains the active bank. The preserved drift servo now consumes correlated raw native render-frame feedback, with bounded clock trim, deferred snap recovery and native jog/readiness guards. Shared hot-cue creation/replacement/deletion and label/color/loop metadata now converge per slot with exact load identity and retained author sequence guards. Trigger transport retains its resolved target independently of later metadata. The main programme cue point is also shared: Shift-CUE sets it at the playhead, CUE holds audition from it and returns on release, and CUE during playback stops there. MIDI Learn includes Set main cue at playhead and supports its existing modifier/deck-bank mappings. Point edits alone do not seek playback or change private headphone CUE. Fresh placements wait for actual native render-clock readiness. Current shared loop controls include manual IN/OUT, pending markers, auto-loop, resize, boundary adjustment, exit/reloop and atomic hot-loop targets. The native scheduler retains current/pending plans through reconnect, snapshots, succession and cold raw restoration. Loop correction uses the existing servo against unfolded render positions. Shared jog/nudge/scratch now streams immediate hand input with bounded held-input refresh, native anchored release, gesture contention, cold-hand recovery and departed-author recovery. Automated musical tests use isolated same-PC native apps with hardware mains muted. Master Tempo is now a persistent shared deck switch: the host seeds it from local settings, all participants can edit it, snapshots retain competing-author order and cold engine upload restores the resolved value. Actual native acceptance verifies the audio pitch response at a changed playback speed through reconnect, audio restart and host succession. Sound Color FX now has six selectors and a global PARAM control in the FX drawer; click a lit selector again for OFF. The channel COLOR knobs retain their individual amounts and centre bypass. FILTER remains the startup default. All selectors/PARAM support MIDI Learn and highlighted picking; shared type/PARAM survive reconnect/audio-engine restart/succession. All 12 Beat FX controls now use ordered shared facts, including atomic channel/master assignment and a session-referenced manual phase. Manual BPM is retained while AUTO follows a deck. Initial shared FX grid submission waits for clock sync and refreshes after clock steps. Actual native acceptance verifies Echo audio, dry recovery with retained tails, reconnect, cold restart and new-peer control; internal FX delay buffers are not transferred. Shared grid edits now propagate live as compact load-scoped overrides, including uniform variable-grid shifts and explicit constant conversion. Prepared analysis stays immutable; existing cue/loop/playback seconds are preserved. Shared edits do not create private grid-cache files. Normal Room UI, shared launch quantization and locally tested native direct connectivity are implemented. Ordinary startup remains Offline Solo. Independent two-computer native performance remains an acceptance gate; keep the previously verified full application as a reference. Evidence/limits: docs/NATIVE-1.0-PROGRESS.md.

Policy checks: add --policy-tests to the build command for the separate non-shipping SyzygyPolicyTests target. Run its executable through native-frontend/tools/check-session-policy.cjs and --journal-tests. The actual clock/servo/journal implementations remain release-optimized; only policy-test JSON marshalling has an MSVC compiler workaround. See the report for exact paths and executed counts.

For a portable Windows preview, commit the native sources and build the app first. Use the license files from the JUCE checkout and the exact Node.js distribution used for that build.

    python native-frontend/tools/package.py --app BUILD/SyzygyNative_artefacts/Release --output NEW.zip --report PREVIEW-NOTES.md --juce-license PATH/TO/JUCE/LICENSE.md --node-license PATH/TO/NODE-DISTRIBUTION/LICENSE

The archive includes the Node.js license as `NODE-LICENSE.txt`. The packager refuses source or runtime mismatches and existing outputs, and verifies every archived file against its hash.

Explicit acceptance CLI modes automatically create an isolated temporary profile when SYZYGY_NATIVE_PREVIEW_HOME is unset, then remove that owned folder at shutdown. A caller-provided test directory is respected. Ordinary startup keeps its normal profile.

Remaining shared-control gates include SYNC/master-deck selection and launch quantization. Normal room entry remains disabled pending recovery and entry-policy acceptance. This is a development checkpoint, not 1.0.

Native SYNC planning is implemented and reference-tested (tempo match, gentle two-stage phase correction, aligned start, leader selection and pending-action retiming). A two-engine scheduler acceptance passes. Automatic tempo-follow/held-action recovery now uses the native runtime, while normal SYNC/master controls remain incomplete.

Shared correction-plan transport is now atomic at journal/wire publication, with retained slide stages and ordered SYNC/master control paths. Native capability syncfollow-14 is required (service protocol 21). Normal UI/MIDI SYNC/master bindings remain incomplete.

Pending follow calculations now retime own scheduled transports, rebuild pending corrections and guard delayed loop alignment by exact track/author/sequence. Differential and actual-engine contracts cover these calculations. Automatic follow publication and deferred runtime ownership are now bound: actual tempo-widget tests generate follow and correction actions without supplying calculated plans. Normal SYNC/master/MIDI controls remain pending. Cold held-jog restoration is local checkpoint placement rather than a timestamped musical launch, avoiding queued render-lead compensation; normal shared transport keeps its existing timestamps.
