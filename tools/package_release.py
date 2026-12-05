"""Release archive packager for MHW Overlay (mhw_overlay.dll).

Produces a clean game-loadable release zip under dist/ containing ONLY the
runtime files loaded by Monster Hunter: World:
  - nativePC/plugins/mhw_overlay.dll
  - nativePC/plugins/mhw_overlay.ini
"""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import sys
import zipfile

DEFAULT_VERSION = "1.0.0"
GAME_BUILD_TAG = "15.23"

# Strictly game-loadable runtime files ONLY: (archive_rel_path, repo_rel_path)
RELEASE_FILES: tuple[tuple[str, str], ...] = (
    ("nativePC/plugins/mhw_overlay.dll", "build/mhw_overlay.dll"),
    ("nativePC/plugins/mhw_overlay.ini", "mhw_overlay.ini"),
)

EXPECTED_MEMBERS: tuple[str, ...] = tuple(arc for arc, _ in RELEASE_FILES)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().upper()


def verify_inputs(repo_root: Path) -> list[tuple[str, Path, str]]:
    resolved: list[tuple[str, Path, str]] = []
    missing: list[Path] = []
    for arc_path, rel_src in RELEASE_FILES:
        src = repo_root / rel_src
        if not src.is_file():
            missing.append(src)
            continue
        if src.stat().st_size == 0:
            raise ValueError(f"Release payload file is empty: {src}")
        resolved.append((arc_path, src, sha256_file(src)))

    if missing:
        names = ", ".join(str(p.relative_to(repo_root)) for p in missing)
        raise FileNotFoundError(
            f"Missing release payload files ({names}). Run build.bat first."
        )
    return resolved


def write_and_verify_zip(
    out_path: Path, items: list[tuple[str, Path, str]]
) -> tuple[str, list[str]]:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(
        out_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9
    ) as zf:
        for arc_path, src_path, _ in items:
            zf.write(src_path, arcname=arc_path)

    with zipfile.ZipFile(out_path, "r") as zf:
        bad = zf.testzip()
        if bad is not None:
            raise RuntimeError(f"Zip CRC check failed at member: {bad}")
        actual_members = tuple(zf.namelist())
        if actual_members != EXPECTED_MEMBERS:
            raise AssertionError(
                f"Zip member list mismatch!\n"
                f"  Expected: {EXPECTED_MEMBERS}\n"
                f"  Actual:   {actual_members}"
            )
        # Double-check member byte hashes match source files
        for arc_path, _, expected_sha in items:
            member_sha = hashlib.sha256(zf.read(arc_path)).hexdigest().upper()
            if member_sha != expected_sha:
                raise AssertionError(
                    f"Zip member SHA-256 mismatch for {arc_path}: "
                    f"expected {expected_sha}, got {member_sha}"
                )

    return sha256_file(out_path), list(actual_members)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Package clean game-loadable release zip for mhw_overlay."
    )
    parser.add_argument(
        "--version",
        default=DEFAULT_VERSION,
        help=f"Release semantic version without leading 'v' (default: {DEFAULT_VERSION}).",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help="Optional explicit output zip path (defaults to dist/mhw-overlay-v<ver>-15.23.zip).",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify all payload files and checksums without writing a zip.",
    )
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    items = verify_inputs(repo_root)

    for arc_path, src_path, digest in items:
        size = src_path.stat().st_size
        print(f"  [OK] {arc_path:<42} {size:>9} B  SHA256={digest}")

    if args.check:
        print(f"Verified {len(items)}/{len(RELEASE_FILES)} release payload entries.")
        return 0

    ver = args.version.lstrip("vV")
    out_path = (
        args.out.resolve()
        if args.out is not None
        else (repo_root / "dist" / f"mhw-overlay-v{ver}-{GAME_BUILD_TAG}.zip").resolve()
    )
    zip_sha, members = write_and_verify_zip(out_path, items)
    print(f"\nCreated:    {out_path} ({out_path.stat().st_size} bytes)")
    print(f"Members:    {members}")
    print(f"ZIP SHA256: {zip_sha}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
