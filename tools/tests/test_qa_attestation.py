from __future__ import annotations

import hashlib
import importlib.util
import tempfile
import unittest
from pathlib import Path

_SPEC = importlib.util.spec_from_file_location(
    "qa_attestation", Path(__file__).resolve().parents[1] / "qa_attestation.py"
)
assert _SPEC is not None and _SPEC.loader is not None
qa_attestation = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(qa_attestation)


class QaAttestationTests(unittest.TestCase):
    def test_statement_contains_schema_and_subjects(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            artifact = Path(tmp) / "openbof-linux-x64"
            artifact.write_bytes(b"artifact")
            out = Path(tmp) / "attestation.json"
            rc = qa_attestation.main(
                [
                    "--out",
                    str(out),
                    "--commit-sha",
                    "a" * 40,
                    "--tree-sha",
                    "b" * 40,
                    "--artifact",
                    str(artifact),
                    "--timestamp",
                    "2026-12-31T00:00:00Z",
                    "--status",
                    "FAIL",
                    "--blocking-failure",
                    "sanitizer finding",
                ]
            )
            self.assertEqual(rc, 0)
            statement = __import__("json").loads(out.read_text(encoding="utf-8"))

        self.assertEqual(statement["_type"], qa_attestation.STATEMENT_TYPE)
        self.assertEqual(statement["predicateType"], qa_attestation.PREDICATE_TYPE)
        self.assertEqual(statement["subject"][0]["digest"]["sha1"], "a" * 40)
        self.assertEqual(
            statement["subject"][1]["digest"]["sha256"],
            hashlib.sha256(b"artifact").hexdigest(),
        )
        predicate = statement["predicate"]
        self.assertEqual(predicate["attestationType"], "openbof.attestation.v1")
        self.assertEqual(predicate["schemaVersion"], "1.0.0")
        self.assertEqual(predicate["verdict"]["status"], "FAIL")
        self.assertEqual(predicate["verdict"]["blockingFailures"], ["sanitizer finding"])
        self.assertEqual(predicate["verdict"]["generatedAtUtc"], "2026-12-31T00:00:00Z")


if __name__ == "__main__":
    unittest.main()
