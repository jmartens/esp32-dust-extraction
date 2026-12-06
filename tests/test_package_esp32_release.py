"""Tests for independently downloadable firmware release assets."""

import hashlib
import json
import shlex
from pathlib import Path

import pytest

from scripts.package_esp32_release import package_firmware


def make_build(path: Path, target: str) -> dict[str, bytes]:
    """Create representative ESP-IDF build output for a target."""
    path.mkdir()
    (path / "project_description.json").write_text(
        json.dumps({"target": target}), encoding="utf-8"
    )
    images = {
        "bootloader/bootloader.bin": b"bootloader",
        "partition_table/partition-table.bin": b"partition table",
        "open_extraction.bin": target.encode(),
        "extra/data.bin": b"data",
    }
    lines = ["--flash_mode dio --flash_freq 80m --flash_size 4MB"]
    for address, (name, data) in zip(
        ("0x0", "0x8000", "0x10000", "0x200000"), images.items()
    ):
        image = path / name
        image.parent.mkdir(parents=True, exist_ok=True)
        image.write_bytes(data)
        lines.append(f"{address} {name}")
    (path / "flash_args").write_text("\n".join(lines), encoding="utf-8")
    return images


@pytest.mark.parametrize("target", ["esp32", "esp32c6"])
def test_target_assets_match_flash_arguments_and_manifest(tmp_path: Path, target: str) -> None:
    """Preserve generated flash metadata and bytes under target-specific names."""
    build = tmp_path / target
    images = make_build(build, target)
    output = tmp_path / "dist"
    package_firmware(build, output, "abc123", target)

    manifest = json.loads((output / f"{target}-manifest.json").read_text(encoding="utf-8"))
    assert manifest["target"] == target
    assert manifest["source_commit"] == "abc123"
    args = shlex.split((output / f"{target}-flash_args").read_text(encoding="utf-8"))
    assert args[:6] == ["--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "4MB"]
    assert len(manifest["images"]) == len(images)
    for item, (source, data), address in zip(
        manifest["images"], images.items(), ("0x0", "0x8000", "0x10000", "0x200000")
    ):
        name = f"{target}-{Path(source).name}"
        assert item == {
            "path": name,
            "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
            "flash_address": address,
        }
        assert (output / name).read_bytes() == data
        assert args[args.index(address) + 1] == name
    assert (output / f"{target}-README.md").is_file()


def test_rejects_build_for_another_target_before_writing_assets(tmp_path: Path) -> None:
    """Reject a mislabeled build before creating release assets."""
    build = tmp_path / "build"
    make_build(build, "esp32")
    output = tmp_path / "dist"
    with pytest.raises(ValueError, match="target"):
        package_firmware(build, output, "abc123", "esp32c6")
    assert not output.exists()


def test_both_targets_can_share_release_asset_directory(tmp_path: Path) -> None:
    """Uploading both targets cannot overwrite any release asset."""
    output = tmp_path / "dist"
    esp32 = tmp_path / "esp32"
    c6 = tmp_path / "esp32c6"
    make_build(esp32, "esp32")
    make_build(c6, "esp32c6")
    package_firmware(esp32, output, "abc123", "esp32")
    first = {p.name: p.read_bytes() for p in output.iterdir()}
    package_firmware(c6, output, "abc123", "esp32c6")
    assert {name: (output / name).read_bytes() for name in first} == first
    assert len(list(output.iterdir())) == 2 * len(first)


def test_rejects_missing_build_target_metadata(tmp_path: Path) -> None:
    """A missing ESP-IDF target must never be guessed."""
    build = tmp_path / "build"
    make_build(build, "esp32")
    (build / "project_description.json").write_text("{}", encoding="utf-8")
    output = tmp_path / "dist"
    with pytest.raises(ValueError, match="target"):
        package_firmware(build, output, "abc123", "esp32")
    assert not output.exists()
