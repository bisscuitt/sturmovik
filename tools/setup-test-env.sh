#!/bin/sh
# Create the repo's git-ignored .venv and install tests/requirements.txt into it.
# The test scripts pick .venv/bin/python up automatically (see tests/pyenv.sh); PY=... overrides.
#   tools/setup-test-env.sh [python3-binary]
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PYBIN=${1:-${PY:-python3}}
"$PYBIN" -m venv "$ROOT/.venv"
"$ROOT/.venv/bin/python" -m pip install --quiet --upgrade pip
"$ROOT/.venv/bin/python" -m pip install --quiet -r "$ROOT/tests/requirements.txt"
"$ROOT/.venv/bin/python" -c "import unicorn, PIL; print('test env ready:', '$ROOT/.venv', '(unicorn', unicorn.__version__ + ')')"
