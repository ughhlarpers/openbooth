# macOS acceptance runbook

Use this for a macOS release candidate. Record the artifact
build-run commit and URL, both archive hashes and sidecars, the Mac
model/architecture, OS, audio device, MIDI devices, and network path used. Keep
archive checks, hosted build results, and physical Mac results separate.

Do not substitute a hosted software result for launch, listening, controller,
or separate-network evidence.

## Inputs

Run the commands from the repository root. Set these in the shell that will
run the archive checks. The ZIPs must remain untouched until after the first
hash and verifier commands.

```sh
export ARTIFACT_RUN_URL="https://github.com/ughhlarpers/syzygy/actions/runs/..."
export CANDIDATE_SHA="<head SHA shown by that workflow run>"
export RUNBOOK_SHA="$(git rev-parse HEAD)"
export OUT="$PWD/test-output/macos-acceptance-$(date +%Y%m%d-%H%M%S)"
export ARM64_ZIP="/path/to/syzygy-native-macos-arm64.zip"
export X86_64_ZIP="/path/to/syzygy-native-macos-x86_64.zip"
mkdir -p "$OUT"
{
  printf 'artifact_run=%s\n' "$ARTIFACT_RUN_URL"
  printf 'candidate_sha=%s\n' "$CANDIDATE_SHA"
  printf 'runbook_checkout_sha=%s\n' "$RUNBOOK_SHA"
} | tee "$OUT/candidate.txt"
```

Take `CANDIDATE_SHA` from the build run that produced the ZIPs, not from the
runbook checkout. The checkout may be newer. If the two SHAs differ, keep both
in the evidence and do not describe the ZIPs as that checkout's build.

## 1. Verify the untouched archives

Use Python 3 and a Bash shell with `shasum`. This section does not launch the app.

```sh
(
set -e -o pipefail
export ARM64_SIDECAR="$ARM64_ZIP.sha256"
export X86_64_SIDECAR="$X86_64_ZIP.sha256"
test -f "$ARM64_SIDECAR" && test -f "$X86_64_SIDECAR"
shasum -a 256 "$ARM64_ZIP" "$X86_64_ZIP" | tee "$OUT/archive-sha256.txt"
(cd "$(dirname "$ARM64_ZIP")" && shasum -a 256 -c "$(basename "$ARM64_SIDECAR")") \
  | tee "$OUT/archive-arm64-sidecar.txt"
(cd "$(dirname "$X86_64_ZIP")" && shasum -a 256 -c "$(basename "$X86_64_SIDECAR")") \
  | tee "$OUT/archive-x86_64-sidecar.txt"
python3 native-frontend/tools/verify-macos-archive.py \
  --archive "$ARM64_ZIP" --arch arm64 --expect-source-commit "$CANDIDATE_SHA" \
  --report "$OUT/archive-arm64.json"
python3 native-frontend/tools/verify-macos-archive.py \
  --archive "$X86_64_ZIP" --arch x86_64 --expect-source-commit "$CANDIDATE_SHA" \
  --report "$OUT/archive-x86_64.json"
python3 native-frontend/tools/test-verify-macos-archive.py \
  --fixture "$ARM64_ZIP" --arch arm64 --expect-source-commit "$CANDIDATE_SHA" \
  --out "$OUT/negative-arm64.json"
python3 native-frontend/tools/test-verify-macos-archive.py \
  --fixture "$X86_64_ZIP" --arch x86_64 --expect-source-commit "$CANDIDATE_SHA" \
  --out "$OUT/negative-x86_64.json"
)
```

Both published sidecars must verify. Both positive reports must show `PASS`
and the build-run SHA, and both negative suites must show `PASS`. Keep the
artifact's `<name>.zip.sha256` files with the unchanged archives. Builds from a
dirty checkout or a source ZIP can run locally without a recorded source commit.
Candidate verification requires a clean checkout and the exact build-run SHA.

## 2. Record bundle and dependency versions

Extract only after step 1. `lipo` is the authoritative architecture check and
requires macOS; the verifier's Mach-O check also runs on the archive itself.

```sh
ditto -x -k "$ARM64_ZIP" "$OUT/arm64"
ditto -x -k "$X86_64_ZIP" "$OUT/x86_64"
export APP="$OUT/arm64/Syzygy Native Preview.app"
export EXE="$APP/Contents/MacOS/Syzygy Native Preview"
export RTC="$APP/Contents/Resources/Network/vendor/rtc/node_modules/@node-datachannel/darwin-arm64/node_datachannel.node"
plutil -p "$APP/Contents/Info.plist" | tee "$OUT/info-plist.txt"
for file in "$EXE" "$APP/Contents/MacOS/node" "$RTC"; do
  printf '%s: ' "$file"
  lipo -archs "$file"
done | tee "$OUT/arm64-lipo.txt"
shasum -a 256 "$EXE" "$APP/Contents/MacOS/node" "$RTC" \
  | tee "$OUT/arm64-executable-sha256.txt"
python3 - "$APP/Contents/Resources/build-evidence.json" \
  "$APP/Contents/Resources/Network/vendor/rtc/macos-rtc-lock.json" \
  "$APP/Contents/Resources/Network/vendor/rtc/node_modules/node-datachannel/package.json" \
  "$APP/Contents/Resources/Network/vendor/rtc/node_modules/@node-datachannel/darwin-arm64/package.json" <<'PY'
import json, sys
manifest, lock, package, binding = (json.load(open(path, encoding="utf-8")) for path in sys.argv[1:5])
print(json.dumps({
    "sourceCommit": manifest.get("sourceCommit"),
    "nodeVersion": manifest.get("nodeVersion"),
    "juceCommit": manifest.get("juceCommit"),
    "engineMode": manifest.get("engineMode"),
    "rtcLock": lock.get("version"),
    "rtcPackage": package.get("version"),
    "selectedBindingPackage": binding.get("version"),
    "rtcArchives": {key: value.get("package") for key, value in lock.get("archives", {}).items()},
}, indent=2))
PY
```

Repeat the `lipo`, hash and version commands for the x86_64 bundle, substituting
`$OUT/x86_64`, `darwin-x64`, and the x86_64 app path. Record whether the app and
Node are thin or universal and whether the selected peer binding matches the
archive architecture. Save the Mac endpoint record with its executable hash and
selected RTC binding package version.

## 3. Launch, permissions, and signature status

This section requires macOS. Run it with the arm64 bundle first, then repeat
with x86_64 on an Intel Mac or under the appropriate hosted runner.

```sh
test -x "$EXE" && test -x "$APP/Contents/MacOS/node"
xattr -lr "$APP" | tee "$OUT/arm64-xattr.txt"
codesign -dv --verbose=4 "$APP" > "$OUT/arm64-codesign-info.txt" 2>&1
printf 'codesign_info_exit=%s\n' "$?" | tee "$OUT/arm64-codesign-info.exit"
codesign --verify --deep --strict --verbose=2 "$APP" > "$OUT/arm64-codesign-verify.txt" 2>&1
printf 'codesign_verify_exit=%s\n' "$?" | tee "$OUT/arm64-codesign-verify.exit"
spctl --assess --type execute --verbose=4 "$APP" > "$OUT/arm64-spctl.txt" 2>&1
printf 'spctl_exit=%s\n' "$?" | tee "$OUT/arm64-spctl.exit"
```

Normal Finder-style launch of the untouched bundle (LaunchServices/Gatekeeper
path):

```sh
open -n "$APP"
printf 'open_exit=%s\n' "$?" | tee "$OUT/arm64-open.exit"
sleep 5
pgrep -fl 'Syzygy Native Preview' | tee "$OUT/arm64-finder-processes.txt"
```

Direct binary launch is a separate diagnostic path and does not qualify Finder,
Gatekeeper, or notarization behavior:

```sh
SYZYGY_NATIVE_PREVIEW_HOME="$OUT/arm64-direct-profile" "$EXE" \
  > "$OUT/arm64-direct.log" 2>&1 &
echo $! | tee "$OUT/arm64-direct-pid.txt"
sleep 5
pgrep -fl 'Syzygy Native Preview' | tee "$OUT/arm64-direct-processes.txt"
```

Confirm the main window opens, the app is responsive, and quitting/reopening
with the same profile works. Keep the Finder-style and direct-binary results
separate. Record `codesign`/`spctl` output **and exit codes**; an unsigned
development bundle is expected to fail until signing is done. Do not mark
signing, notarization, or Gatekeeper acceptance as passed from an unsigned run.

## 4. Software recording check

This is a deterministic Mac/hosted check; it does not prove physical audio
routing.

```sh
for i in 1 2 3 4 5; do
  mkdir -p "$OUT/source-playback/$i"
  "$EXE" --source-playback-test "$OUT/source-playback/$i/result.json" || break
done
python3 - "$OUT/source-playback" <<'PY'
import json, pathlib, sys
root = pathlib.Path(sys.argv[1])
bad = []
for index in range(1, 6):
    path = root / str(index) / "result.json"
    report = json.loads(path.read_text()) if path.is_file() else {}
    if report.get("status") != "PASS" or report.get("audioDeviceOpened") is not False:
        bad.append((index, report))
    for field in ("takeOpeningRejected", "takeIncompleteVisible", "takeSavedVisible"):
        if report.get(field) is not True:
            bad.append((index, field, report.get(field)))
print(json.dumps({"status": "FAIL" if bad else "PASS", "failures": bad}, indent=2))
raise SystemExit(bool(bad))
PY
```

## 5. Physical audio routing and listening

Requires a Mac, an audio interface or the intended output device, and
headphones/monitors at a safe level. Follow
[Attended booth acceptance](BOOTH-ACCEPTANCE.md), but use the `.app` executable
path from step 2.

Record:

- device name and channel mode (stereo or speakers/headphones split);
- programme and headphone levels before raising them;
- pause/resume, disable/reopen audio, and channel routing changes;
- private CUE isolation: deck B audible in headphones and absent from the
  programme recording while deck A remains audible;
- any dropouts, discontinuities, or device reconnects.

This is the only section that can qualify audible routing and listening.

## 6. MIDI and recording lifecycle

Requires a Mac and physical controllers for the controller pass. The software
profile/MIDI fixture can run without hardware:

```sh
python3 native-frontend/tools/profile-isolation-acceptance.py \
  --exe "$EXE" --out "$OUT/midi" --reload
```

Then follow the MIDI steps in [Attended booth acceptance](BOOTH-ACCEPTANCE.md):
connect each player/mixer separately, verify PLAY/CUE/tempo/jog and picker
persistence, then test disconnect/reconnect. Use the private CUE and recording
steps in the same document for the physical take, saved WAV, and headphone
isolation. Record controller models/firmware and whether the run used physical
or software MIDI.

## 7. Mixed-OS room

### Same-platform, same-workstation smoke test (`pair`)

`pair` starts both roles from one executable on one workstation. It checks the
service and selected carrier from that machine only; it is not mixed-OS or
separate-network acceptance.

```sh
python3 native-frontend/tools/mixed-room-acceptance.py pair \
  --exe "$EXE" --out "$OUT/mixed-pair-relay" --path relay --recover
```

### Actual mixed-OS coverage: Mac host + Windows guest

Use a Mac host and a Windows guest on genuinely separate networks. See
[Mixed-platform Internet room acceptance](MIXED-OS-ROOM-ACCEPTANCE.md). Prepare
both commands before starting and exchange the room code privately.

Save the Mac endpoint record first:

```sh
{
  echo "endpoint=mac-host"
  lipo -archs "$EXE"
  shasum -a 256 "$EXE"
  python3 - "$APP/Contents/Resources/build-evidence.json" \
    "$APP/Contents/Resources/Network/vendor/rtc/node_modules/node-datachannel/package.json" \
    "$APP/Contents/Resources/Network/vendor/rtc/node_modules/@node-datachannel/darwin-arm64/package.json" <<'PY'
import json, sys
manifest, package, binding = (json.load(open(path, encoding="utf-8")) for path in sys.argv[1:4])
print("node_version=" + str(manifest.get("nodeVersion")))
print("rtc_package_version=" + str(package.get("version")))
print("selected_rtc_binding_version=" + str(binding.get("version")))
PY
} | tee "$OUT/mac-endpoint.txt"
```

Save the Windows guest endpoint record from the extracted Windows folder:

```powershell
$guest = '.\Syzygy Native Preview.exe'
@(
  "os_arch=$([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture)",
  "exe_sha256=$((Get-FileHash $guest -Algorithm SHA256).Hash.ToLower())",
  "node_version=$((Get-Content .\build-evidence.json | ConvertFrom-Json).nodeVersion)",
  "rtc_package_version=$((Get-Content .\Network\vendor\rtc\node_modules\node-datachannel\package.json | ConvertFrom-Json).version)",
  "selected_rtc_binding_version=$((Get-Content .\Network\vendor\rtc\node_modules\@node-datachannel\win32-x64-msvc\package.json | ConvertFrom-Json).version)"
) | Tee-Object -FilePath .\guest-endpoint.txt
```

```sh
# Mac host
python3 native-frontend/tools/mixed-room-acceptance.py host \
  --exe "$EXE" --out "$OUT/mixed-host-auto" --path auto --recover

# Windows guest, from the extracted Windows folder; use the printed code
python .\tools\mixed-room-acceptance.py guest \
  --exe '.\Syzygy Native Preview.exe' --out .\test-guest-auto \
  --path auto --recover --room-code ABCDEFGHJK
```

Copy only the guest `result.json` to the Mac as `guest-auto.json` and compare:

```sh
python3 native-frontend/tools/mixed-room-acceptance.py compare \
  --host "$OUT/mixed-host-auto/result.json" --guest "$OUT/guest-auto.json" \
  --out "$OUT/mixed-auto-result.json" --expect-recovery \
  --expect-host-sha256 "$(shasum -a 256 "$EXE" | cut -d ' ' -f1)" \
  --expect-guest-sha256 "$GUEST_EXE_SHA256"
```

Set `GUEST_EXE_SHA256` to the `exe_sha256` value recorded independently on the
Windows endpoint. `--expect-exe` applies when both reports came from one
executable, for example in a same-platform `pair` run. Repeat with `--path direct` and
`--path relay` if qualifying both carriers.
Record whether each endpoint was on a separate network, the observed carrier,
bulk-byte totals, and the exact archive hashes. A same-workstation pair does not
qualify separate-network behavior.

## Evidence status

| Check | Needs | Status |
| --- | --- | --- |
| Artifact build-run SHA, checksum sidecars, verifier, negative fixtures | Python 3 workstation | Candidate pending |
| Bundle/version/lipo/executable hash/RTC binding recording | macOS for `lipo`; archive inspection elsewhere | Candidate pending |
| Finder launch, permissions, signature/Gatekeeper | Mac | Pending; signing separate |
| Direct-binary diagnostic launch | Mac | Pending; not Finder/Gatekeeper evidence |
| Software recording | Mac or hosted macOS | Pending |
| Physical audio routing/listening | Mac + audio device + headphones/monitors | Pending |
| MIDI controller pass | Mac + controllers | Pending |
| Same-platform, same-workstation smoke (`pair`) | One workstation with a runtime | Pending; not mixed-OS or separate-network |
| Actual mixed-OS coverage (Mac host + Windows guest) | Mac + Windows endpoints + separate networks | Pending |

Hosted macOS/mixed-OS jobs that executed zero steps because of account billing
must not be treated as evidence and should not be rerun for this runbook.
Signing, notarization, launch, audio, and MIDI stay separate from archive
packaging checks.
