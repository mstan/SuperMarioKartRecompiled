#!/usr/bin/env sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ENGINE=${SNESRECOMP_ROOT:-$ROOT/snesrecomp}
if [ "${SNESRECOMP_PROFILE_MANIFEST+x}" = x ]; then
  set -- --no-default-profiles "$@"
  [ -z "$SNESRECOMP_PROFILE_MANIFEST" ] || set -- --profile "$SNESRECOMP_PROFILE_MANIFEST" "$@"
fi
exec sh "$ENGINE/tools/regen_project.sh" --project-root "$ROOT" "$@"
