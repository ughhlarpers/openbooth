"""Verify a macOS archive's runtime identities, architectures and licenses."""
import argparse, collections, hashlib, json, pathlib, re, stat, struct, sys, zipfile

CPU = {0x0100000c: "arm64", 0x01000007: "x86_64", 0x0000000c: "arm", 0x00000007: "x86"}


def macho_arches(data):
    if len(data) < 8:
        raise AssertionError("Mach-O file is too short")
    big = struct.unpack(">I", data[:4])[0]
    little = struct.unpack("<I", data[:4])[0]
    if big in (0xcafebabe, 0xcafebabf):
        count = struct.unpack(">I", data[4:8])[0]
        stride = 32 if big == 0xcafebabf else 20
        rows = []
        for index in range(min(count, 8)):
            at = 8 + index * stride
            rows.append(CPU.get(struct.unpack(">I", data[at:at + 4])[0], "unknown"))
        return set(rows)
    if little in (0xfeedface, 0xfeedfacf):
        return {CPU.get(struct.unpack("<I", data[4:8])[0], "unknown")}
    if big in (0xfeedface, 0xfeedfacf):
        return {CPU.get(struct.unpack(">I", data[4:8])[0], "unknown")}
    raise AssertionError("Not a Mach-O file")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=pathlib.Path, required=True)
    parser.add_argument("--arch", choices=("arm64", "x86_64"), required=True)
    parser.add_argument("--app", default="Syzygy Native Preview.app")
    parser.add_argument("--report", type=pathlib.Path)
    parser.add_argument("--expect-source-commit", help="Full build checkout SHA from the producing workflow")
    args = parser.parse_args()
    if args.expect_source_commit and not re.fullmatch(r"[0-9a-f]{40}", args.expect_source_commit):
        parser.error("--expect-source-commit must be a full lowercase Git SHA")
    rtc_dir = "darwin-arm64" if args.arch == "arm64" else "darwin-x64"
    prefix = args.app + "/Contents/"
    runtime = [
        prefix + "Info.plist",
        prefix + "MacOS/Syzygy Native Preview",
        prefix + "MacOS/node",
        prefix + "Resources/Network/room-client.mjs",
        prefix + "Resources/Network/track-transfers.mjs",
        prefix + "Resources/Network/native-peer.mjs",
        prefix + "Resources/Network/reliable-lane.mjs",
        prefix + "Resources/Network/vendor/ws/wrapper.mjs",
        prefix + "Resources/Network/vendor/rtc/NOTICE.md",
        prefix + "Resources/Network/vendor/rtc/node_modules/@node-datachannel/" + rtc_dir + "/node_datachannel.node",
        prefix + "Resources/build-evidence.json",
    ]
    licenses = [prefix + "Resources/JUCE-LICENSE.md",
                prefix + "Resources/NODE-LICENSE.txt",
                prefix + "Resources/Network/vendor/ws/LICENSE",
                prefix + "Resources/Network/vendor/rtc/node_modules/node-datachannel/LICENSE",
                prefix + "Resources/Network/vendor/rtc/node_modules/detect-libc/LICENSE"]
    result = {"status": "FAIL", "archive": str(args.archive.resolve()),
              "arch": args.arch, "report": str(args.report) if args.report else None}
    try:
        with zipfile.ZipFile(args.archive) as archive:
            assert archive.testzip() is None, "corrupt archive member"
            entries = archive.namelist()
            duplicates = [name for name, count in collections.Counter(entries).items() if count > 1]
            assert not duplicates, "duplicate archive entry: " + duplicates[0]
            names = set(entries)
            for name in runtime + licenses:
                assert name in names, "missing required file: " + name
            for name in licenses:
                assert len(archive.read(name)) > 0, "empty license: " + name
            manifest_name = prefix + "Resources/build-evidence.json"
            manifest = json.loads(archive.read(manifest_name))
            source_commit = manifest.get("sourceCommit")
            if args.expect_source_commit:
                assert source_commit == args.expect_source_commit, (
                    f"archive source commit differs: expected {args.expect_source_commit}, found {source_commit!r}")
            assert manifest.get("engineMode") == "source-only", "unexpected engine mode"
            assert manifest.get("chromium") is False, "Chromium runtime must not be bundled"
            required_manifest = [
                "Contents/Info.plist",
                "Contents/MacOS/Syzygy Native Preview",
                "Contents/MacOS/node",
                "Contents/Resources/Network/vendor/rtc/node_modules/@node-datachannel/" + rtc_dir + "/node_datachannel.node",
                "Contents/Resources/JUCE-LICENSE.md",
                "Contents/Resources/NODE-LICENSE.txt",
            ]
            for name in required_manifest:
                assert name in manifest["files"], "required file missing from manifest: " + name
            manifest_rel = "Contents/Resources/build-evidence.json"
            app_prefix = args.app + "/"
            actual = {name[len(app_prefix):] for name in entries
                      if name.startswith(app_prefix) and not name.endswith("/")
                      and name[len(app_prefix):] != manifest_rel}
            recorded = set(manifest["files"])
            missing = sorted(actual - recorded)
            extra = sorted(recorded - actual)
            assert not missing, "app file missing from manifest: " + missing[0]
            assert not extra, "manifest references absent app file: " + extra[0]
            for name, expected in manifest["files"].items():
                assert hashlib.sha256(archive.read(args.app + "/" + name)).hexdigest() == expected, name
            for name in ("MacOS/Syzygy Native Preview", "MacOS/node"):
                mode = archive.getinfo(prefix + name).external_attr >> 16
                assert mode & stat.S_IXUSR, "executable mode missing: " + name
            lock = json.loads(archive.read(prefix + "Resources/Network/vendor/rtc/macos-rtc-lock.json"))
            assert lock.get("version"), "missing native peer version pin"
            for key, package in (("arm64", "darwin-arm64"), ("x86_64", "darwin-x64")):
                pin = lock.get("archives", {}).get(key) or {}
                assert pin.get("package") == package, f"missing {key} native peer pin"
                assert isinstance(pin.get("bytes"), int) and pin["bytes"] > 0, f"invalid {key} native peer size pin"
                assert isinstance(pin.get("integrity"), str) and pin["integrity"].startswith("sha512-"), f"invalid {key} native peer integrity pin"
            peer = json.loads(archive.read(prefix + "Resources/Network/vendor/rtc/node_modules/node-datachannel/package.json"))
            assert peer.get("version") == lock["version"], "bundled native peer version differs from the lock"
            binding = json.loads(archive.read(prefix + "Resources/Network/vendor/rtc/node_modules/@node-datachannel/" + rtc_dir + "/package.json"))
            assert binding.get("version") == lock["version"], "selected native binding version differs from the lock"
            assert manifest.get("nodeVersion", "").split(".")[0] == "24", "unexpected Node version evidence"
            checks = {
                "MacOS/Syzygy Native Preview": args.arch,
                "MacOS/node": args.arch,
                "Resources/Network/vendor/rtc/node_modules/@node-datachannel/" + rtc_dir + "/node_datachannel.node": args.arch,
            }
            architectures = {}
            for name, expected in checks.items():
                arches = macho_arches(archive.read(prefix + name))
                architectures[name] = sorted(arches)
                assert expected in arches, f"{name} is {sorted(arches)}, expected {expected}"
            result.update(status="PASS", filesVerified=len(manifest["files"]),
                          licenses=[pathlib.PurePosixPath(name).name for name in licenses],
                          architectures=architectures,
                          sourceCommit=source_commit,
                          rtcVersion=lock["version"], bindingVersion=binding.get("version"),
                          nodeVersion=manifest.get("nodeVersion"))
    except Exception as error:
        result["error"] = str(error)
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(result, indent=2), encoding="utf-8")
        raise
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
