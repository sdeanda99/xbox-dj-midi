#!/usr/bin/env bash
# Build xbox-dj-midi on macOS and install its config and Mixxx mapping.
# Run Mixxx once first so that its settings folder exists.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

brew install sdl3 cmake pkgconf cairo pango json-glib
[[ -d /Applications/Mixxx.app ]] || brew install --cask mixxx

cmake -S "$ROOT" -B "$ROOT/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT/build" -j"$(sysctl -n hw.ncpu)"
ctest --test-dir "$ROOT/build" --output-on-failure

CFG="$HOME/.config/xbox-dj-midi"
mkdir -p "$CFG"
[[ -f "$CFG/config.json" ]] || cp "$ROOT/config/config.json" "$CFG/config.json"
[[ -f "$CFG/hud_layout.json" ]] || cp "$ROOT/config/hud_layout.macos.json" "$CFG/hud_layout.json"

# The official Mixxx build is sandboxed; its settings live in its container.
MIXXX_DIR="$HOME/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx"
if [[ -d "$MIXXX_DIR" ]]; then
    mkdir -p "$MIXXX_DIR/controllers"
    cp "$ROOT"/mixxx/Xbox_DJ_MIDI.midi.{xml,js} "$MIXXX_DIR/controllers/"
    echo "Mixxx mapping installed."
    # A fresh Mixxx has no settings file yet: enable the controller in it.
    if [[ ! -f "$MIXXX_DIR/mixxx.cfg" ]]; then
        printf '[Controller]\nXbox_DJ_MIDI 1\n\n[ControllerPreset]\nXbox_DJ_MIDI %s\n' \
            "$MIXXX_DIR/controllers/Xbox_DJ_MIDI.midi.xml" > "$MIXXX_DIR/mixxx.cfg"
        echo "Controller enabled in Mixxx."
    else
        echo "In Mixxx: Preferences -> Controllers -> Xbox DJ MIDI, load the mapping and enable it."
    fi
else
    echo "Mixxx has not been run yet: open it once, quit it, then re-run this script."
fi
echo "Done. Start everything with: $ROOT/scripts/xbox-dj-start-macos"
