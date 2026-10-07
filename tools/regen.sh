#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

PYTHON="${PYTHON:-$(command -v python3 || command -v python || true)}"
if [ -z "$PYTHON" ]; then
  echo "regen.sh: no python3/python interpreter found on PATH" >&2
  exit 1
fi

SNESRECOMP_ROOT="${SNESRECOMP_ROOT:-./snesrecomp}"
EXPECTED_SHA256="2ada8919688087be60a6a48cace8f877add60c45d2e5d09e2442faa55be62a49"

if [ ! -f "$SNESRECOMP_ROOT/tools/v2_emit.py" ]; then
  echo "regen.sh: SNESRECOMP_ROOT is not a snesrecomp checkout: $SNESRECOMP_ROOT" >&2
  exit 1
fi

if [ ! -f smk.sfc ]; then
  echo "regen.sh: stage verified Super Mario Kart USA ROM as smk.sfc first." >&2
  exit 1
fi

ACTUAL_SHA256="$("$PYTHON" - <<'PY'
from pathlib import Path
import hashlib
print(hashlib.sha256(Path("smk.sfc").read_bytes()).hexdigest())
PY
)"
if [ "$ACTUAL_SHA256" != "$EXPECTED_SHA256" ]; then
  echo "regen.sh: smk.sfc SHA-256 mismatch" >&2
  echo "  expected: $EXPECTED_SHA256" >&2
  echo "  actual:   $ACTUAL_SHA256" >&2
  exit 1
fi

ANALYSIS_BACKEND="${SNESRECOMP_ANALYSIS_BACKEND:-native}"
PROFILE_MANIFEST="${SNESRECOMP_PROFILE_MANIFEST-recomp/attract_profile.json}"
case "$ANALYSIS_BACKEND" in
  native|python|auto) ;;
  *) echo "regen.sh: invalid SNESRECOMP_ANALYSIS_BACKEND: $ANALYSIS_BACKEND" >&2; exit 2 ;;
esac
PROFILE_ARGS=()
if [ -n "$PROFILE_MANIFEST" ]; then
  if [ ! -f "$PROFILE_MANIFEST" ]; then
    echo "regen.sh: profile manifest not found: $PROFILE_MANIFEST" >&2
    exit 2
  fi
  PROFILE_ARGS=(--profile-manifest "$PROFILE_MANIFEST")
  # The committed default profile predates ROM identity fields. Bind only
  # this default to the canonical ROM already verified above; an explicitly
  # supplied custom manifest must carry its own identity.
  if [ -z "${SNESRECOMP_PROFILE_MANIFEST+x}" ]; then
    PROFILE_ARGS+=(--legacy-profile-rom-sha256 "$EXPECTED_SHA256")
  fi
fi

if [ "$ANALYSIS_BACKEND" = native ]; then
  "$PYTHON" "$SNESRECOMP_ROOT/tools/build_native_analyzer.py"
fi

"$PYTHON" "$SNESRECOMP_ROOT/tools/v2_emit.py" --rom smk.sfc \
  --cfg-dir recomp --out-dir src/gen --cfg-roots --no-host-root-scan \
  --analysis-backend "$ANALYSIS_BACKEND" "${PROFILE_ARGS[@]}"
"$PYTHON" "$SNESRECOMP_ROOT/tools/v2_sync_funcs_h.py" \
  --cfg-dir recomp --out recomp/funcs.h
