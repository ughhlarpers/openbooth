"""Negative fixtures for verify-macos-archive.py."""
import argparse, copy, hashlib, json, pathlib, struct, subprocess, sys, tempfile, warnings, zipfile

VERIFY = pathlib.Path(__file__).with_name("verify-macos-archive.py")
APP = "Syzygy Native Preview.app/"
MANIFEST = APP + "Contents/Resources/build-evidence.json"


def run(archive, arch, expected_commit):
    command = [sys.executable, str(VERIFY), "--archive", str(archive), "--arch", arch]
    if expected_commit:
        command.extend(["--expect-source-commit", expected_commit])
    proc = subprocess.run(command, capture_output=True, text=True)
    return proc.returncode, proc.stdout + proc.stderr


def rewrite(source, target, mutate):
    with zipfile.ZipFile(source) as zin:
        entries = [(info, zin.read(info.filename)) for info in zin.infolist()]
    mutate(entries)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", UserWarning)
        with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as zout:
            for info, data in entries:
                zout.writestr(info, data)


def edit_manifest(entries, arch, mutate):
    for index, (info, data) in enumerate(entries):
        if info.filename == MANIFEST:
            manifest = json.loads(data)
            mutate(manifest, arch)
            entries[index] = (info, json.dumps(manifest, indent=2).encode())
            return
    raise AssertionError("manifest missing from fixture")


def set_manifest_hash(manifest, name, data):
    manifest["files"][name] = hashlib.sha256(data).hexdigest()


def wrong_arch(data, expected):
    other = 0x01000007 if expected == "arm64" else 0x0100000c
    out = bytearray(data)
    little = struct.unpack("<I", out[:4])[0]
    big = struct.unpack(">I", out[:4])[0]
    if little in (0xfeedface, 0xfeedfacf):
        struct.pack_into("<I", out, 4, other)
        return bytes(out)
    if big in (0xcafebabe, 0xcafebabf):
        count = struct.unpack(">I", out[4:8])[0]
        stride = 32 if big == 0xcafebabf else 20
        for index in range(count):
            struct.pack_into(">I", out, 8 + index * stride, other)
        return bytes(out)
    raise AssertionError("fixture app is not Mach-O")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fixture", type=pathlib.Path, required=True)
    parser.add_argument("--arch", choices=("arm64", "x86_64"), required=True)
    parser.add_argument("--out", type=pathlib.Path)
    parser.add_argument("--expect-source-commit")
    args = parser.parse_args()
    arch = args.arch
    rtc = "darwin-arm64" if arch == "arm64" else "darwin-x64"
    app_path = "Contents/MacOS/Syzygy Native Preview"
    license_path = "Contents/Resources/JUCE-LICENSE.md"
    binding_path = "Contents/Resources/Network/vendor/rtc/node_modules/@node-datachannel/" + rtc + "/package.json"
    result = {"status": "FAIL", "fixture": str(args.fixture), "arch": arch, "cases": {}}
    with tempfile.TemporaryDirectory(prefix="SyzygyMacArchive-") as scratch:
        scratch = pathlib.Path(scratch)
        code, output = run(args.fixture, arch, args.expect_source_commit)
        assert code == 0, "fixture must pass the verifier first: " + output

        def case(name, mutate, expected):
            path = scratch / (name + ".zip")
            rewrite(args.fixture, path, mutate)
            rc, text = run(path, arch, args.expect_source_commit)
            assert rc != 0, name + " unexpectedly passed"
            assert expected in text, name + " failed for the wrong reason: " + text[-800:]
            result["cases"][name] = {"status": "PASS", "matched": expected}

        def missing_hash(entries):
            def mutate(manifest, _arch):
                manifest["files"].pop(license_path)
            edit_manifest(entries, arch, mutate)
        case("missing-hash", missing_hash, "required file missing from manifest")

        def empty_manifest(entries):
            def mutate(manifest, _arch):
                manifest["files"] = {}
            edit_manifest(entries, arch, mutate)
        case("empty-manifest", empty_manifest, "required file missing from manifest")

        if args.expect_source_commit:
            def missing_commit(entries):
                edit_manifest(entries, arch, lambda manifest, _: manifest.pop("sourceCommit"))
            case("missing-source-commit", missing_commit, "archive source commit differs")

            def different_commit(entries):
                other = ("1" if args.expect_source_commit[0] == "0" else "0") + args.expect_source_commit[1:]
                edit_manifest(entries, arch, lambda manifest, _: manifest.update(sourceCommit=other))
            case("different-source-commit", different_commit, "archive source commit differs")

        def omitted_helper(entries):
            def mutate(manifest, _arch):
                manifest["files"].pop("Contents/Resources/Network/room-client.mjs")
            edit_manifest(entries, arch, mutate)
        case("omitted-helper-digest", omitted_helper, "app file missing from manifest")

        def missing_plist(entries):
            entries[:] = [(info, data) for info, data in entries
                          if info.filename != APP + "Contents/Info.plist"]
            def mutate(manifest, _arch):
                manifest["files"].pop("Contents/Info.plist", None)
            edit_manifest(entries, arch, mutate)
        case("missing-plist", missing_plist, "missing required file: " + APP + "Contents/Info.plist")

        def duplicate(entries):
            for info, data in list(entries):
                if info.filename == APP + license_path:
                    entries.append((copy.copy(info), data))
                    return
            raise AssertionError("license entry missing from fixture")
        case("duplicate-entry", duplicate, "duplicate archive entry")

        def wrong_arch_case(entries):
            original = None
            for index, (info, data) in enumerate(entries):
                if info.filename == APP + app_path:
                    original = wrong_arch(data, arch)
                    entries[index] = (info, original)
                    break
            if original is None:
                raise AssertionError("app executable missing from fixture")
            def mutate(manifest, _arch):
                set_manifest_hash(manifest, app_path, original)
            edit_manifest(entries, arch, mutate)
        case("wrong-architecture", wrong_arch_case, "expected " + arch)

        def binding_version(entries):
            changed = None
            for index, (info, data) in enumerate(entries):
                if info.filename == APP + binding_path:
                    package = json.loads(data)
                    package["version"] = "0.0.0"
                    changed = json.dumps(package, indent=2).encode()
                    entries[index] = (info, changed)
                    break
            if changed is None:
                raise AssertionError("selected binding package.json missing from fixture")
            def mutate(manifest, _arch):
                set_manifest_hash(manifest, binding_path, changed)
            edit_manifest(entries, arch, mutate)
        case("binding-version", binding_version, "selected native binding version differs")

    result["status"] = "PASS"
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
