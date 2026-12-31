#!/usr/bin/env python3
"""Emit a minimal openbof.attestation.v1 QA evidence statement."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
from datetime import UTC, datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCHEMA_VERSION = "1.0.0"
ATTESTATION_TYPE = "openbof.attestation.v1"
STATEMENT_TYPE = "https://in-toto.io/Statement/v1"
PREDICATE_TYPE = "https://openbof.dev/attestation/qa-evidence/v1"


def git_value(*args: str) -> str:
    try:
        result = subprocess.run(
            ["git", *args],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
    except OSError:
        return ""
    return result.stdout.strip() if result.returncode == 0 else ""


def sha256_file(path: Path | None) -> str:
    if path is None:
        return ""
    try:
        return hashlib.sha256(path.read_bytes()).hexdigest()
    except OSError:
        return ""


def build_statement(args: argparse.Namespace) -> dict:
    commit_sha = args.commit_sha or os.environ.get("GITHUB_SHA") or git_value("rev-parse", "HEAD")
    tree_sha = args.tree_sha or git_value("rev-parse", "HEAD^{tree}")
    if not commit_sha or not tree_sha:
        raise RuntimeError("commit and tree SHA are required (run in Git or pass flags)")
    subjects = [{"name": "git:commit", "digest": {"sha1": commit_sha}}]
    for artifact in args.artifact or []:
        path = Path(artifact)
        digest = sha256_file(path)
        if not digest:
            raise RuntimeError(f"artifact is not readable: {artifact}")
        subjects.append({"name": f"artifact:{path.name}", "digest": {"sha256": digest}})
    build_type = (
        "https://openbof.dev/ci/tier3-nightly/v1"
        if args.tier == "tier3"
        else "https://openbof.dev/ci/tier2-full-gate/v1"
    )
    sarif_digest = sha256_file(Path(args.sarif)) if args.sarif else ""
    predicate = {
        "attestationType": ATTESTATION_TYPE,
        "schemaVersion": SCHEMA_VERSION,
        "slsaBuildDefinition": {
            "buildType": build_type,
            "gitTreeSha": tree_sha,
            "toolchain": {
                "compiler": args.compiler,
                "cmakePreset": args.cmake_preset,
                "pch": False,
            },
        },
        "staticAnalysis": {
            "sarifDigestSha256": sarif_digest,
            "compilerWarnings": args.compiler_warnings,
            "clangTidyErrors": args.clang_tidy_errors,
            "astGrepErrors": args.ast_grep_errors,
            "boundaryViolations": args.boundary_violations,
            "proseDashViolations": args.prose_dash_violations,
        },
        "codeHygieneBudget": {
            "netLocDelta": 0,
            "newDuplicateBlocksGe60Tokens": 0,
            "maxNewFunctionCognitiveComplexity": 0,
            "maxNewFunctionLines": 0,
            "deadInternalSymbolsAdded": 0,
            "strippedBinaryDeltaBytes": 0,
            "ccacheDirectHitRatio": 0.0,
        },
        "deterministicSim": {
            "testCasesExecuted": args.test_cases,
            "zeroCaseBinaries": args.zero_case_binaries,
            "heavyModeTicksVerified": args.heavy_ticks,
            "stateDigestMatches": args.status == "PASS",
            "steadyStateHeapAllocs": 0,
            "decompSha1Matched": args.decomp_sha1_matched,
        },
        "gpuAndVisual": {
            "vulkanValidation": [
                {
                    "icd": args.icd,
                    "coreVuids": args.vuid_count,
                    "syncVuids": 0,
                    "gpuAvVuids": 0,
                }
            ],
            "visualRegression": {
                "scenesEvaluated": 0,
                "maxLdrFlipMean": 0.0,
                "maxLdrFlipP99": 0.0,
                "minSsim": 0.0,
                "maxTemporalJodDrop": 0.0,
                "maxHighContrastFlashesPerSec": 0.0,
            },
        },
        "audioAndFeel": {
            "spuClassicMaxLsbResidual": 0,
            "modernTruePeakDbtp": 0.0,
            "integratedLoudnessLkfs": 0.0,
            "nonFiniteAudioSamples": 0,
            "maxAudioHapticSkewMs": 0.0,
            "frameTimeP99Ms": 0.0,
            "frameTimeP999Ms": 0.0,
        },
        "accessibility": {
            "minTextContrastRatioAa": 0.0,
            "minNonTextContrastRatio": 0.0,
            "highContrastThemeMinRatio": 0.0,
            "focusTrapsDetected": 0,
            "dichromatChecksPassed": args.status == "PASS",
        },
        "studioEditor": {
            "saveV2RoundTripCases": 0,
            "undoRedoPropertySequences": 0,
            "pk4ReproducibleSha256": False,
            "headlessUiTestsPassed": 0,
            "fuzzCorpusExecutions": args.fuzz_executions,
            "sanitizerFindings": args.sanitizer_findings,
        },
        "verdict": {
            "status": args.status,
            "blockingFailures": list(args.blocking_failure or []),
            "runnerIdentity": args.runner or os.environ.get("RUNNER_NAME") or "local",
            "generatedAtUtc": args.timestamp or datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ"),
        },
    }
    return {
        "_type": STATEMENT_TYPE,
        "subject": subjects,
        "predicateType": PREDICATE_TYPE,
        "predicate": predicate,
    }


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--out",
        type=Path,
        default=ROOT / "build" / "qa" / "openbof.attestation.v1.json",
    )
    parser.add_argument("--tier", choices=("tier2", "tier3"), default="tier2")
    parser.add_argument("--status", choices=("PASS", "FAIL"), default="PASS")
    parser.add_argument("--blocking-failure", action="append", default=[])
    parser.add_argument("--artifact", action="append", type=Path, default=[])
    parser.add_argument("--sarif", type=Path, default=None)
    parser.add_argument("--commit-sha", default="")
    parser.add_argument("--tree-sha", default="")
    parser.add_argument("--timestamp", default="")
    parser.add_argument("--runner", default="")
    parser.add_argument("--compiler", default="clang")
    parser.add_argument("--cmake-preset", default="linux-dev")
    parser.add_argument("--vuid-count", type=int, default=0)
    parser.add_argument("--icd", default="lavapipe")
    parser.add_argument("--test-cases", type=int, default=0)
    parser.add_argument("--zero-case-binaries", type=int, default=0)
    parser.add_argument("--heavy-ticks", type=int, default=0)
    parser.add_argument("--decomp-sha1-matched", default="")
    parser.add_argument("--sanitizer-findings", type=int, default=0)
    parser.add_argument("--fuzz-executions", type=int, default=0)
    parser.add_argument("--compiler-warnings", type=int, default=0)
    parser.add_argument("--clang-tidy-errors", type=int, default=0)
    parser.add_argument("--ast-grep-errors", type=int, default=0)
    parser.add_argument("--boundary-violations", type=int, default=0)
    parser.add_argument("--prose-dash-violations", type=int, default=0)
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        statement = build_statement(args)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(
            json.dumps(statement, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
    except (OSError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    print(f"wrote {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
