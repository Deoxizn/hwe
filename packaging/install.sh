#!/bin/bash
# hwe install script. Builds with meson, installs to ~/.local, wires Hexciri hooks.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PREFIX="${HOME}/.local"

missing=()
for command in meson ninja gcc pkg-config ffmpeg socat python3 cmake; do
  command -v "$command" >/dev/null 2>&1 || missing+=("$command")
done
if ((${#missing[@]})); then
  printf 'missing: %s\n' "${missing[@]}" >&2
  printf '%s\n' \
    'On Hexciri (Arch-based), install the prerequisites with:' \
    '  sudo pacman -S --needed meson ninja gcc pkgconf wayland wayland-protocols libglvnd libepoxy mpv ffmpeg systemd-libs socat python cmake qt6-declarative' >&2
  exit 1
fi

if ! pkg-config --print-errors --exists wayland-client wayland-egl egl glesv2 gl epoxy \
    'mpv >= 0.35' libavformat libavcodec libavutil libswscale libsystemd Qt6Quick Qt6Test; then
  printf '%s\n' \
    'Install the required libraries:' \
    '  sudo pacman -S --needed wayland libglvnd libepoxy mpv ffmpeg systemd-libs qt6-declarative' >&2
  exit 1
fi

echo "==> build"
meson setup --reconfigure -Dbuildtype=release "${ROOT}/build" "${ROOT}" >/dev/null 2>&1 || \
  meson setup -Dbuildtype=release "${ROOT}/build" "${ROOT}"
ninja -C "${ROOT}/build"
meson test -C "${ROOT}/build"
cmake -S "${ROOT}/qml-plugin" -B "${ROOT}/build-qml" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="${PREFIX}" -DCMAKE_INSTALL_LIBDIR=lib \
  -DBUILD_TESTING=ON
cmake --build "${ROOT}/build-qml"
ctest --test-dir "${ROOT}/build-qml" --output-on-failure
cmake --install "${ROOT}/build-qml"

echo "==> install binaries to ${PREFIX}/bin"
install_binary() {
  local source="$1" name="$2"
  install -Dm755 "$source" "${PREFIX}/bin/${name}.new.$$"
  mv -f "${PREFIX}/bin/${name}.new.$$" "${PREFIX}/bin/${name}"
}
install_binary "${ROOT}/build/src/cli/hwe" hwe
install_binary "${ROOT}/build/src/daemon/hwed" hwed
install_binary "${ROOT}/build/src/render/hwe-render" hwe-render
install -Dm755 "${ROOT}/hooks/hwe-idle" "${PREFIX}/bin/hwe-idle"

echo "==> install config"
if [[ ! -f "${HOME}/.config/hwe/config.toml" ]]; then
  install -Dm644 "${ROOT}/config/config.toml" "${HOME}/.config/hwe/config.toml"
else
  echo "    keep existing ~/.config/hwe/config.toml"
fi

echo "==> install systemd unit"
install -Dm644 "${ROOT}/systemd/hwed.service" "${HOME}/.config/systemd/user/hwed.service"
systemctl --user daemon-reload

echo "==> theme-set hook: skipped (no verified Hexciri hook CLI yet)"
# Hexciri has no verified `hexciri hook install` CLI, so the theme-set hook
# (hooks/theme-set.d/10-hwe-sync) is NOT installed by this script. Install it
# by hand once the hook CLI exists, or wire it from the Hexciri update unit.

echo "==> shell background plugin is managed by hwed at runtime"

echo "==> enable and (re)start hwed.service"
systemctl --user enable hwed.service
systemctl --user restart hwed.service

echo "QML consumers need ${PREFIX}/lib/qt6/qml in their QML_IMPORT_PATH."
echo "done. run: hwe status"
