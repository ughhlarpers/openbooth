"""App-local VC143 runtime required by the Windows desktop executable."""

WINDOWS_CRT_DLLS = (
    "msvcp140.dll",
    "msvcp140_atomic_wait.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
)


def required_windows_crt(folder):
    files = tuple(folder / name for name in WINDOWS_CRT_DLLS)
    missing = [file.name for file in files if not file.is_file() or file.stat().st_size == 0]
    if missing:
        raise SystemExit(f"Missing app-local Windows runtime in {folder}: {', '.join(missing)}")
    return files
