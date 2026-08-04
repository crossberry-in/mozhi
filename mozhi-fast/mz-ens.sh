#!/usr/bin/env bash
# =============================================================================
# mz-ens — Mozhi environment space (ens), like a Python virtualenv.
#
# Creates an isolated environment where `import pkg` works from any folder,
# and `mz add` installs packages into the environment's library.
#
# Usage:
#   source mz-ens.sh create <name>        # create + activate an env
#   source mz-ens.sh activate <name>      # activate an existing env
#   source mz-ens.sh deactivate           # leave the current env
#   mz-ens.sh list                        # list environments
#
# Once activated (MZ_ENV is set), from any directory:
#   mozhi-fast add <pkg>      # installs into the env's lib
#   mozhi-fast file.mz        # `import pkg` resolves from the env lib
#
# Env root: $HOME/.mozhi/ens/<name>/
#   libs/   <- packages (MZ_LIB)
#   bin/    <- tools
# =============================================================================
set -e
ENVS_DIR="${MOZHI_ENVS:-$HOME/.mozhi/ens}"

_mz_ens_export() {
  export MZ_ENV="$1"
  export MZ_LIB="$1/libs"
  export MZ_ENVS_DIR="$ENVS_DIR"
  echo "✅ mz-ens: activated '$2'"
  echo "   env  = $1"
  echo "   libs = $1/libs"
  echo "   Now run:  mozhi-fast add <pkg>   then   mozhi-fast file.mz  (import works from any folder)"
}

case "${1:-}" in
  create)
    NAME="${2:?usage: source mz-ens.sh create <name>}"
    [ "$NAME" = "." ] && NAME="$(basename "$PWD")"
    DIR="$ENVS_DIR/$NAME"
    mkdir -p "$DIR/libs" "$DIR/bin"
    # write an activate script (like a venv)
    cat > "$DIR/activate" <<EOF
# mz-ens activate script (source me)
export MZ_ENV="$DIR"
export MZ_LIB="$DIR/libs"
export MZ_ENVS_DIR="$ENVS_DIR"
export PATH="$DIR/bin:\$PATH"
echo "✅ mz-ens: '$NAME' activated"
EOF
    echo "mz-ens: created environment '$NAME' at $DIR"
    echo "Activate it now (so it persists in this shell):"
    echo "   source $DIR/activate"
    _mz_ens_export "$DIR" "$NAME"
    ;;
  activate)
    NAME="${2:?usage: source mz-ens.sh activate <name>}"
    DIR="$ENVS_DIR/$NAME"
    [ -d "$DIR" ] || { echo "❌ env '$NAME' not found (create it first)"; return 1 2>/dev/null || exit 1; }
    [ -f "$DIR/activate" ] && . "$DIR/activate"
    _mz_ens_export "$DIR" "$NAME"
    ;;
  deactivate)
    unset MZ_ENV MZ_LIB
    echo "mz-ens: deactivated"
    ;;
  list)
    echo "mz-ens environments:"
    ls -1 "$ENVS_DIR" 2>/dev/null | sed 's/^/  /'
    [ -n "${MZ_ENV:-}" ] && echo "current: $(basename "$MZ_ENV")"
    ;;
  *)
    echo "usage: source mz-ens.sh create <name> | activate <name> | deactivate"
    echo "       mz-ens.sh list"
    ;;
esac
