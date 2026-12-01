"""Verify all packaged segments, then emit install instructions, hashes and ZIP."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import zipfile


def package(root, output):
    merged = output / "ESP32-S3-RLCD-4.2-Xiaozhi-Media-16MB.bin"
    data = merged.read_bytes()
    if len(data) != 16 * 1024 * 1024:
        raise ValueError("Expected a 16 MB image")
    partitions = {}
    for line in (root / "tools/partitions.csv").read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            fields = [part.strip() for part in line.split(",")]
            partitions[fields[0]] = (int(fields[3], 0), int(fields[4], 0))
    segments = [
        ("bootloader.bin", root / "build/bootloader/bootloader.bin", 0, 0x8000),
        ("partition-table.bin", root / "build/partition_table/partition-table.bin", 0x8000, 0x1000),
        ("application.bin", root / "build/LinTOS.bin", *partitions["factory"]),
        ("srmodels.bin", root / "build/srmodels/srmodels.bin", *partitions["model"]),
    ]
    appdata = partitions["appdata"][0]
    segments += [("font_zh.bin", root / "components/ui/fonts/font_zh.bin", appdata + 0x400000, 0x80000),
                 ("font_zh16.bin", root / "components/ui/fonts/font_zh16.bin", appdata + 0x480000, 0x40000),
                 ("apps.bin", root / "build/apps_l.bin", *partitions["apps"])]
    records = {}
    for name, source, offset, limit in segments:
        payload = source.read_bytes()
        if not payload or len(payload) > limit or data[offset:offset + len(payload)] != payload:
            raise ValueError(f"Invalid or missing image segment: {name}")
        records[name] = {"offset": hex(offset), "bytes": len(payload),
                         "sha256": hashlib.sha256(payload).hexdigest()}
    for name in ("nvs", "phy_init"):
        offset, size = partitions[name]
        if data[offset:offset + size] != b"\xff" * size:
            raise ValueError(f"Unexpected private/calibration data in {name}")
    lock = root / "dependencies.lock"
    source_hash = hashlib.sha256()
    inputs = [root / "CMakeLists.txt", root / "tools/sdkconfig.defaults", root / "tools/partitions.csv"]
    for directory in ("main", "components"):
        inputs.extend(path for path in (root / directory).rglob("*") if path.is_file())
    for path in sorted(inputs):
        source_hash.update(path.relative_to(root).as_posix().encode() + b"\0")
        source_hash.update(hashlib.sha256(path.read_bytes()).digest())
    roms_included = all((root / "system_image" / name).is_file() for name in ("8.BIN", "E.BIN"))
    manifest = {"hardware": "ESP32-S3-RLCD-4.2", "idf": "6.0.3",
                "image": merged.name, "flash_offset": "0x0", "bytes": len(data),
                "sha256": hashlib.sha256(data).hexdigest(), "segments": records,
                "dependency_lock_sha256": hashlib.sha256(lock.read_bytes()).hexdigest(),
                "build_source_sha256": source_hash.hexdigest(),
                "hardware_flashed": False, "dictionary_roms_included": roms_included}
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (output / "INSTALL.md").write_text(
        "# ESP32-S3-RLCD-4.2 Xiaozhi Media\n\n"
        "Full-install image for ESP32-S3-RLCD-4.2, 16 MB Flash / 8 MB Octal PSRAM.\n\n"
        "This image includes the application, Chinese fonts, empty apps filesystem and WakeNet model.\n"
        "See manifest.json for optional dictionary ROM inclusion. No device credentials are included.\n"
        "No hardware flashing was performed.\n\n"
        "Back up user data before installation: writing this full image ERASES existing NVS settings and apps.\n\n"
        "```sh\npython -m esptool --chip esp32s3 -b 460800 write-flash "
        "--flash-mode dio --flash-size 16MB --flash-freq 80m 0x0 " + merged.name + "\n```\n",
        encoding="utf-8")
    shutil.copyfile(root / "LICENSE", output / "LICENSE")
    shutil.copyfile(root / "THIRD_PARTY_NOTICES.md", output / "THIRD_PARTY_NOTICES.md")
    for directory in ("components", "managed_components", "licenses"):
        for source in (root / directory).rglob("*"):
            name = source.name.lower()
            if source.is_file() and (directory == "licenses" or any(
                    word in name for word in ("license", "copying", "notice", "ofl.txt"))):
                target = output / source.relative_to(root) if directory == "licenses" else (
                    output / "licenses" / source.relative_to(root))
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
    idf_license = Path(os.environ["IDF_PATH"]) / "LICENSE"
    target = output / "licenses/esp-idf/LICENSE"
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(idf_license, target)
    files = [merged, output / "manifest.json", output / "INSTALL.md", output / "LICENSE",
             output / "THIRD_PARTY_NOTICES.md", *sorted((output / "licenses").rglob("*"))]
    files = [path for path in files if path.is_file()]
    sums = output / "SHA256SUMS.txt"
    sums.write_text("".join(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  "
                            f"{path.relative_to(output).as_posix()}\n" for path in files), encoding="utf-8")
    with zipfile.ZipFile(output / "ESP32-S3-RLCD-4.2-Xiaozhi-Media.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for path in files + [sums]:
            archive.write(path, path.relative_to(output))
    print(f"Verified {len(segments)} segments; full image SHA-256: {manifest['sha256']}")


if __name__ == "__main__":
    package(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
