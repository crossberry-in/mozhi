#!/usr/bin/env bash
# Portable process-wall-clock runner; all actual measurement is in compare.py.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$HERE/compare.py" "$@"
