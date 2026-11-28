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


class AuditTest(unittest.TestCase):
    def audit(self, row: str) -> list[str]:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            readme = root / "README.md"
            evidence = root / "evidence.json"
            readme.write_text(HEADER + row + "\n")
            evidence.write_text(json.dumps({"devices": DEVICES}))
            return face_readme_audit.audit(readme, evidence)

    def test_face_isv_without_aidl_label_fails(self):
        failures = self.audit(
            "| motorola signature | vantage | `face-service.face-isv` | none |"
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("no (AIDL N) label", failures[0])

    def test_face_isv_with_matching_aidl_label_passes(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face-service.face-isv` (AIDL 4) | none |"
        )
        self.assertEqual(failures, [])

    def test_face_isv_with_wrong_aidl_label_fails(self):
        failures = self.audit(
            "| motorola signature | vantage "
            "| `face-service.face-isv` (AIDL 1) | none |"
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("dump says 4", failures[0])

    def test_hidl_row_without_aidl_label_passes(self):
        failures = self.audit("| moto g200 5G | xpeng | none | none |")
        self.assertEqual(failures, [])

    def test_wrong_model_fails(self):
        failures = self.audit(
            "| moto edge 30 | xpeng | none | none |"
        )
        self.assertEqual(len(failures), 1, failures)
        self.assertIn("does not match dump models", failures[0])


if __name__ == "__main__":
    unittest.main()
