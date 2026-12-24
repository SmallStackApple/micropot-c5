#!/usr/bin/env python3
"""Package flashable ESP-IDF outputs and verification metadata for CI."""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import shutil
from pathlib import Path


def package_firmware(
    build_dir: Path,
    output_dir: Path,
    *,
    commit: str,
    idf_version: str,
    target: str,
) -> Path:
    flasher_path = build_dir / "flasher_args.json"
    flasher = json.loads(flasher_path.read_text(encoding="utf-8"))
    flash_files = flasher.get("flash_files") or {}
    if not flash_files:
        raise ValueError(f"No flash_files found in {flasher_path}")

    if output_dir.exists():
        shutil.rmtree(output_dir)
    output_dir.mkdir(parents=True)

    staged: dict[str, str] = {}
    for offset, relative in flash_files.items():
        source = build_dir / relative
        if not source.is_file():
            raise FileNotFoundError(f"Flash image listed for {offset} is missing: {source}")
        destination_name = Path(relative).name
        if destination_name in staged.values():
            raise ValueError(f"Duplicate staged flash filename: {destination_name}")
        shutil.copy2(source, output_dir / destination_name)
        staged[str(offset)] = destination_name

    for extra in ("micropot_c5.elf", "micropot_c5.map"):
        source = build_dir / extra
        if source.is_file():
            shutil.copy2(source, output_dir / extra)
    for report in ("build.log", "size-report.txt"):
        source = build_dir / report
        if source.is_file():
            shutil.copy2(source, output_dir / report)

    write_args = [str(arg) for arg in flasher.get("write_flash_args", [])]
    ordered_files = sorted(staged.items(), key=lambda item: int(item[0], 16))
    flash_command = " ".join([
        "esptool.py",
        f"--chip {target}",
        "write_flash",
        *write_args,
        *(part for pair in ordered_files for part in pair),
    ])
    (output_dir / "flash-command.txt").write_text(flash_command + "\n", encoding="utf-8")

    checksums = []
    for binary in sorted(output_dir.glob("*.bin")):
        checksums.append(f"{hashlib.sha256(binary.read_bytes()).hexdigest()}  {binary.name}")
    (output_dir / "SHA256SUMS").write_text("\n".join(checksums) + "\n", encoding="utf-8")

    info = [
        f"commit: {commit}",
        f"esp_idf_version: {idf_version}",
        f"target: {target}",
        f"created_utc: {dt.datetime.now(dt.timezone.utc).isoformat()}",
        f"flash_command: {flash_command}",
    ]
    (output_dir / "BUILD-INFO.txt").write_text("\n".join(info) + "\n", encoding="utf-8")
    return output_dir


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build"))
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--commit", default="unknown")
    parser.add_argument("--idf-version", default="unknown")
    parser.add_argument("--target", default="esp32c5")
    args = parser.parse_args()
    output = package_firmware(
        args.build_dir,
        args.output_dir,
        commit=args.commit,
        idf_version=args.idf_version,
        target=args.target,
    )
    print(f"Packaged firmware artifacts into {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
