# Sourced by the test scripts: picks the Python interpreter in $PY.
#   1. $PY if set (PYTHON is accepted as an alias),
#   2. the repo's .venv (tools/setup-test-env.sh creates it) if present,
#   3. python3 from PATH.
# The caller sets REPO or ROOT (the repo root) before sourcing.
_pyroot=${REPO:-${ROOT:-}}
if [ -z "${PY:-}" ]; then
    if [ -n "${PYTHON:-}" ]; then PY=$PYTHON
    elif [ -n "$_pyroot" ] && [ -x "$_pyroot/.venv/bin/python" ]; then PY=$_pyroot/.venv/bin/python
    else PY=python3
    fi
fi
PYTHON=$PY
export PY PYTHON
