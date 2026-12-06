import hashlib
import json
import tempfile
import unittest
from pathlib import Path

from package_esp32_release import (
    APPROVAL_TEST_PROJECT,
    PAIRING_TEST_PROJECT,
    PROJECT_NAME,
    SENSOR_TEST_PROJECT,
    package_firmware,
)


class PackageFirmwareTest(unittest.TestCase):
    def test_packages_each_project_and_rejects_mismatches(self):
        for project in (
            PROJECT_NAME, APPROVAL_TEST_PROJECT, SENSOR_TEST_PROJECT,
            PAIRING_TEST_PROJECT,
        ):
            with self.subTest(project=project), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                build = root / "build"
                build.mkdir()
                (build / "project_description.json").write_text(
                    json.dumps({"target": "esp32c6", "project_name": project})
                )
                images = {
                    "bootloader/bootloader.bin": b"bootloader",
                    "partition_table/partition-table.bin": b"partitions",
                    f"{project}.bin": b"application",
                }
                for name, data in images.items():
                    image = build / name
                    image.parent.mkdir(parents=True, exist_ok=True)
                    image.write_bytes(data)
                (build / "flash_args").write_text(
                    "--flash_mode dio\n0x0 bootloader/bootloader.bin\n"
                    "0x8000 partition_table/partition-table.bin\n"
                    f"0x10000 {project}.bin\n"
                )
                output = root / "output"
                package_firmware(build, output, "commit", "esp32c6", project)
                manifest = json.loads((output / "esp32c6-manifest.json").read_text())
                self.assertEqual(manifest["project"], project)
                for image in manifest["images"]:
                    data = (output / image["path"]).read_bytes()
                    self.assertEqual(image["sha256"], hashlib.sha256(data).hexdigest())
                    self.assertIn(image["path"], (output / "esp32c6-flash_args").read_text())
                other = APPROVAL_TEST_PROJECT if project == PROJECT_NAME else PROJECT_NAME
                with self.assertRaisesRegex(ValueError, "Build project"):
                    package_firmware(build, root / "wrong", "commit", "esp32c6", other)
                with self.assertRaisesRegex(ValueError, "Build target"):
                    package_firmware(build, root / "wrong", "commit", "esp32", project)


if __name__ == "__main__":
    unittest.main()
