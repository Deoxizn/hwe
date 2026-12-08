#!/bin/bash
# hwe uninstall script. Restores the shell background plugin and removes hwe files.
set -euo pipefail

PREFIX="${HOME}/.local"
SHELL_JSON="${HOME}/.config/hexciri/shell.json"

echo "==> stop hwed.service"
systemctl --user disable --now hwed.service 2>/dev/null || true
rm -f "${HOME}/.config/systemd/user/hwed.service"
systemctl --user daemon-reload

echo "==> enable the shell background plugin"
python3 - "$SHELL_JSON" <<'EOF'
import json, os, sys, tempfile
path = sys.argv[1]
try:
    with open(path) as f:
        data = json.load(f)
except FileNotFoundError:
    sys.exit(0)
disabled = data.get("disabledPlugins", [])
if "hexciri.background" in disabled:
    disabled.remove("hexciri.background")
    data["disabledPlugins"] = disabled
    fd, temporary = tempfile.mkstemp(dir=os.path.dirname(path), prefix=".hwe-uninstall-")
    with os.fdopen(fd, "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")
    os.replace(temporary, path)
print("    hexciri.background re-enabled")
EOF
hexciri restart shell 2>/dev/null || true

echo "==> remove theme-set hook"
rm -f "${HOME}/.config/hexciri/hooks/theme-set.d/10-hwe-sync"

echo "==> remove binaries"
rm -f "${PREFIX}/bin/hwe" "${PREFIX}/bin/hwed" "${PREFIX}/bin/hwe-render" "${PREFIX}/bin/hwe-idle"

echo "==> remove the lock feed plugin"
rm -f "${PREFIX}/lib/qt6/qml/Hwe/LockFeed/libhwe_lockfeed.so" \
  "${PREFIX}/lib/qt6/qml/Hwe/LockFeed/qmldir"
rmdir "${PREFIX}/lib/qt6/qml/Hwe/LockFeed" 2>/dev/null || true

echo "done. shell background renderer is active again."
