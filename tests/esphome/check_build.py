"""Compile the example with throwaway credentials and check the resolved components."""

import argparse
import base64
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import tempfile

import yaml


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "esphome"
CACHE = ROOT / ".cache"


def component_versions(build):
    # ESPHome resolves Improv via a machine-specific directory. The generated
    # IDF manifest hash includes that path, and its local version is just "*".
    lock = yaml.safe_load((build / "dependencies.lock").read_text(encoding="utf-8"))
    versions = {}
    for name, component in lock["dependencies"].items():
        if name == "improv/Improv":
            manifest = Path(component["source"]["path"]) / "library.json"
            versions[name] = json.loads(manifest.read_text(encoding="utf-8"))["version"]
        else:
            versions[name] = component["version"]
            if "component_hash" in component:
                versions[name] += " " + component["component_hash"]
    return versions


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-only", action="store_true",
                        help="Compile the original sensors without optional calculations")
    args = parser.parse_args()
    substitutions = []
    if args.base_only:
        substitutions = ["-s", "enable_tank_volume", "false",
                         "-s", "enable_estimated_tds", "false"]
    # ESPHome looks for secrets beside the package before checking the node.
    if (SOURCE / "secrets.yaml").exists():
        sys.exit("Keep secrets.yaml with the private node under local/, outside esphome/.")
    CACHE.mkdir(exist_ok=True)
    data = CACHE / "wm" / ".esphome"
    with tempfile.TemporaryDirectory(dir=CACHE) as scratch:
        node = Path(scratch) / "water-monitor.yaml"
        shutil.copyfile(SOURCE / "examples" / node.name, node)
        credentials = {
            "api_encryption_key": base64.b64encode(secrets.token_bytes(32)).decode("ascii"),
            "ota_password": secrets.token_hex(16),
            "setup_ap_password": secrets.token_hex(16),
        }
        (node.parent / "secrets.yaml").write_text(yaml.safe_dump(credentials), encoding="utf-8")
        subprocess.run(
            [sys.executable, "-m", "esphome", *substitutions, "compile", str(node)],
            cwd=ROOT,
            env={**os.environ, "ESPHOME_DATA_DIR": str(data)},
            check=True,
        )
    resolved = component_versions(data / "build" / "example-water")
    expected = yaml.safe_load((SOURCE / "components.lock").read_text(encoding="utf-8"))
    if resolved != expected:
        sys.exit("ESPHome component versions or hashes changed. Review the build.\n" +
                 yaml.safe_dump(resolved))


if __name__ == "__main__":
    main()
