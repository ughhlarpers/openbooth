#!/usr/bin/env python3
"""Make a per-user Windows installer from a verified OpenBooth portable ZIP."""

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import shutil
import subprocess
import tempfile
from urllib.parse import urlsplit
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
MANIFEST = "build-evidence.json"
APP = "OpenBooth.exe"


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def stage_payload(archive, stage):
    with ZipFile(archive) as bundle:
        manifest = json.loads(bundle.read(MANIFEST))
        if manifest.get("engineMode") != "source-only" or not re.fullmatch(
            r"[0-9a-f]{40}", manifest.get("sourceCommit", "")
        ):
            raise ValueError("Use a packaged source-engine OpenBooth build with a source commit")
        runtime = manifest["files"]
        docs = manifest["documentation"]
        required = {APP, "node.exe", "vcruntime140.dll", "msvcp140.dll",
                    "NODE-LICENSE.txt", "JUCE-LICENSE.md", "MATERIAL-SYMBOLS-LICENSE.txt",
                    "CHAKRA-PETCH-LICENSE.txt"}
        if not required <= (runtime.keys() | docs.keys()):
            raise ValueError("Portable package is missing the executable, runtime, or licenses")
        if set(runtime) & set(docs) or MANIFEST in runtime or MANIFEST in docs:
            raise ValueError("Archive manifest paths overlap")
        expected = {**runtime, **docs}
        names = bundle.namelist()
        if (set(names) != {*expected, MANIFEST}
                or len({name.casefold() for name in names}) != len(names)):
            raise ValueError("Archive entries do not match the package manifest")
        for name in names:
            if (PurePosixPath(name).is_absolute() or PureWindowsPath(name).drive
                    or "\\" in name or any(
                        part.rstrip(" .") != part or not part or ":" in part
                        or PureWindowsPath(part).is_reserved() for part in name.split("/"))):
                raise ValueError(f"Unsafe archive path: {name}")
            dest = stage / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            with bundle.open(name) as source, dest.open("xb") as output:
                shutil.copyfileobj(source, output)
            if name != MANIFEST and digest(dest) != expected[name]:
                raise ValueError(f"Portable package hash mismatch: {name}")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("archive", "iscc", "icon", "output"):
        parser.add_argument(f"--{key}", type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--unsigned-test", action="store_true", help="Produce a local test installer")
    parser.add_argument("--signtool", type=Path)
    parser.add_argument("--certificate-thumbprint")
    parser.add_argument("--timestamp-url")
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?", args.version):
        parser.error("Use a numeric Windows product version")
    signing_input = (args.signtool, args.certificate_thumbprint, args.timestamp_url)
    if args.unsigned_test:
        if any(signing_input):
            parser.error("Unsigned test mode cannot be combined with signing parameters")
    elif (not all(signing_input)
            or not re.fullmatch(r"[0-9A-Fa-f]{40}", args.certificate_thumbprint or "")
            or not urlsplit(args.timestamp_url or "").hostname
            or urlsplit(args.timestamp_url or "").scheme != "https"):
        parser.error("Provide SignTool, a code-signing certificate thumbprint and an HTTPS timestamp URL, or use --unsigned-test")
    compiler = args.iscc.resolve(strict=True)
    icon = args.icon.resolve(strict=True)
    archive = args.archive.resolve(strict=True)
    output = args.output.resolve()
    label = f"OpenBooth-{args.version}-x64-Setup"
    if args.unsigned_test:
        label += "-unsigned-test"
    installer = output / f"{label}.exe"
    checksum = installer.with_suffix(".exe.sha256.txt")
    evidence = installer.with_suffix(".evidence.json")
    if any(path.exists() for path in (installer, checksum, evidence)):
        parser.error("Choose an output directory without an existing installer for this version")
    output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="openbooth-setup-") as scratch:
        stage = Path(scratch) / "payload"
        manifest = stage_payload(archive, stage)
        sign_switches = []
        if not args.unsigned_test:
            signtool = str(args.signtool.resolve(strict=True))
            cmd = [signtool, "sign", "/sha1", args.certificate_thumbprint,
                   "/fd", "SHA256", "/tr", args.timestamp_url, "/td", "SHA256"]
            verify = [signtool, "verify", "/pa", "/all", "/tw"]
            subprocess.run([*cmd, str(stage / APP)], check=True)
            subprocess.run([*verify, str(stage / APP)], check=True)
            manifest["files"][APP] = digest(stage / APP)
            (stage / MANIFEST).write_text(json.dumps(manifest, indent=2), encoding="utf-8")
            # Inno substitutes $f with the quoted path of each file it signs.
            sign_switches = ["/DReleaseSigning", "/SOpenBooth=" + subprocess.list2cmdline(cmd) + " $f"]
        subprocess.run([str(compiler), f"/O{output}", f"/DPayload={stage}",
                        f"/DProductIcon={icon}", f"/DReleaseVersion={args.version}",
                        f"/DOutputName={label}", *sign_switches, str(ROOT / "OpenBooth.iss")], check=True)
        if not args.unsigned_test:
            subprocess.run([*verify, str(installer)], check=True)
        sha = digest(installer)
        checksum.write_text(f"{sha}  {installer.name}\n", encoding="utf-8")
        report = {"installerSha256": sha, "zipSha256": digest(archive), "version": args.version,
                  "sourceCommit": manifest["sourceCommit"], "appSha256": manifest["files"][APP],
                  "testOnlyUnsigned": args.unsigned_test, "installer": str(installer)}
        evidence.write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
