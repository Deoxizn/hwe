#!/bin/bash
# hwe contract tests. Assert Hexciri integration contracts hold.
# Usage: test/contract.sh
set -u

PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); echo "PASS: $1"; }
bad() { FAIL=$((FAIL + 1)); echo "FAIL: $1"; }

LINK="$HOME/.local/state/hexciri/current/background"

if [[ -L $LINK ]]; then
  ok "background symlink exists"
else
  bad "background symlink exists"
fi

if command -v hwe >/dev/null 2>&1; then
  ok "hwe on PATH"
else
  bad "hwe on PATH"
fi

if [[ -S "${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/hwe/hwed.sock" ]]; then
  ok "hwed socket exists"
else
  bad "hwed socket exists"
fi

STATUS=$(hwe status 2>/dev/null || true)
if printf '%s' "$STATUS" | grep -q '"status":"ok"'; then
  ok "hwe status replies ok"
else
  bad "hwe status replies ok"
fi

if printf '%s' "$STATUS" | grep -q '"engine":"shell"'; then
  if hyprctl layers 2>/dev/null | grep -q "hexciri-background"; then
    ok "shell background layer present (still)"
  else
    bad "shell background layer present (still)"
  fi
else
  if [[ -S "${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/hwe/render.sock" ]]; then
    ok "render socket exists"
  else
    bad "render socket exists"
  fi
  if hwe render-status 2>/dev/null | grep -q '"status":"ok"'; then
    ok "hwe render-status replies ok"
  else
    bad "hwe render-status replies ok"
  fi
  if hyprctl layers 2>/dev/null | grep -q "hwe-background"; then
    ok "hwe-background layer present"
  else
    bad "hwe-background layer present"
  fi
fi

echo "pass=$PASS fail=$FAIL"
[[ $FAIL -eq 0 ]]
