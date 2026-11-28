#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: 2026 The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Regression checks for tools/face_readme_audit.py."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import face_readme_audit

HEADER = (
    "| Device | Codename | Vendor face service | Engine libraries |\n"
    "| --- | --- | --- | --- |\n"
)

DEVICES = {
    "vantage": {
        "branch": "user-17-WWV36HV-16-ST1.1-4548c-release-keys",
        "models": ["motorola signature"],
        "aidl": 4,
    },
    "xpeng": {
        "branch": "user-12-S1RX32.50-13-ffb1b-release-keys",
        "models": ["moto g200 5G"],
        "aidl": None,
    },
}

ISV = "android.hardware.biometrics.face-service.face-isv"
SHIM = "android.hardware.biometrics.face@1.0-service.faceauth"
FACE3D = ["libFace3DTA.so", "libFace3D_hlos.so", "libface3d_dev.so"]

UNTARGETED = (
    "\n### Dumps with a face engine this repository does not target\n"
    "\n"
    "* the shim, `face@1.0-service.faceauth`: `corfur`.\n"
)


class AuditTest(unittest.TestCase):
    def audit(
        self,
        row: str,
        face_services: dict[str, list[str]] | None = None,
        extra: str = "",
        face_libraries: dict[str, list[str]] | None = None,
    ) -> list[str]:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            readme = root / "README.md"
            evidence = root / "evidence.json"
            readme.write_text(HEADER + row + "\n" + extra)
            evidence.write_text(
                json.dumps(
                    {
                        "devices": DEVICES,
                        "face_services": face_services or {},
                        "face_libraries": (
                            face_libraries
                            if face_libraries is not None
                            else {codename: [] for codename in DEVICES}
                        ),
                    }
                )
            )
            return face_readme_audit.audit(readme, evidence)

    def test_face_isv_without_aidl_label_fails(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face-service.face-isv` | none |",
            {"vantage": [ISV]},
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("no (AIDL N) label", failures[0])

    def test_face_isv_with_matching_aidl_label_passes(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face-service.face-isv` (AIDL 4) | none |",
            {"vantage": [ISV]},
        )
        self.assertEqual(failures, [])

    def test_face_isv_with_wrong_aidl_label_fails(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face-service.face-isv` (AIDL 1) | none |",
            {"vantage": [ISV]},
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("dump says 4", failures[0])

    def test_hidl_row_without_aidl_label_passes(self):
        failures = self.audit(
            "| moto g200 5G | xpeng | none | none |",
            {"xpeng": []},
        )
        self.assertEqual(failures, [])

    def test_wrong_model_fails(self):
        failures = self.audit("| moto edge 30 | xpeng | none | none |")
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("does not match dump models", failures[0])

    def test_service_absent_from_dump_fails(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face-service.face-isv` (AIDL 4) | none |",
            {"vantage": [SHIM]},
        )
        self.assertTrue(
            any("README service" in failure for failure in failures), failures
        )

    def test_partial_service_name_fails(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face@1.0-service.face` | none |",
            {"vantage": [SHIM]},
        )
        self.assertTrue(
            any("README service" in failure for failure in failures), failures
        )

    def test_service_in_dump_but_row_says_none_fails(self):
        failures = self.audit(
            "| moto g200 5G | xpeng | none in either Android 12 dump | none |",
            {"xpeng": [SHIM]},
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("does not mention it", failures[0])

    def test_service_in_dump_but_row_is_silent_fails(self):
        failures = self.audit("| moto g200 5G | xpeng | | none |", {"xpeng": [SHIM]})
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("does not mention it", failures[0])

    def test_engine_libraries_in_both_directions_pass(self):
        failures = self.audit(
            "| motorola signature | vantage | `face-service.face-isv` (AIDL 4) "
            "| `libFace3DTA.so`, `libFace3D_hlos.so` |",
            {"vantage": [ISV]},
            face_libraries={"vantage": ["libFace3DTA.so", "libFace3D_hlos.so"]},
        )
        self.assertEqual(failures, [])

    def test_engine_library_absent_from_dump_fails(self):
        failures = self.audit(
            "| motorola signature | vantage | `face-service.face-isv` (AIDL 4) "
            "| `libFaceUnlock.so` |",
            {"vantage": [ISV]},
            face_libraries={"vantage": FACE3D},
        )
        self.assertTrue(
            any("README engine library" in failure for failure in failures),
            failures,
        )

    def test_engine_library_in_dump_but_cell_silent_fails(self):
        failures = self.audit(
            "| motorola signature | vantage | `face-service.face-isv` (AIDL 4) "
            "| none |",
            {"vantage": [ISV]},
            face_libraries={"vantage": FACE3D},
        )
        self.assertTrue(
            any("does not mention it" in failure for failure in failures), failures
        )

    def test_untabulated_dump_fails(self):
        failures = self.audit(
            "| moto g200 5G | xpeng | none | none |",
            {"xpeng": [], "corfur": [SHIM]},
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("corfur", failures[0])
        self.assertIn("no row", failures[0])

    def test_untargeted_dump_passes(self):
        failures = self.audit(
            "| moto g200 5G | xpeng | none | none |",
            {"xpeng": [], "corfur": [SHIM]},
            UNTARGETED,
        )
        self.assertEqual(failures, [])

    def test_untargeted_codename_without_dump_fails(self):
        failures = self.audit(
            "| moto g200 5G | xpeng | none | none |",
            {"xpeng": []},
            UNTARGETED,
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("no dump ships a face service", failures[0])


if __name__ == "__main__":
    unittest.main()
