#!/usr/bin/env bash
# Build (and optionally install onto a paired iPhone via devicectl). Never uploads to a store.
# Usage:
#   scripts/build-ios.sh [simulator | device APPLE_DEVELOPMENT_TEAM_ID | install | device-install APPLE_DEVELOPMENT_TEAM_ID]
# Environment overrides:
#   XCODE_APP             path to Xcode.app (defaults to active xcode-select or /Applications/Xcode.app)
#   AUDIOWIRE_BUNDLE_ID   iOS bundle identifier (default: ai.rlab.audiowire)
#   DEVICE                devicectl device identifier or UDID when multiple iPhones are paired
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
mode="${1:-simulator}"
bundle_id="${AUDIOWIRE_BUNDLE_ID:-ai.rlab.audiowire}"

if [[ -z "${DEVELOPER_DIR:-}" ]]; then
  selected="$(xcode-select -p 2>/dev/null || true)"
  if [[ -n "$selected" && -d "$selected/Platforms/iPhoneOS.platform" ]]; then
    export DEVELOPER_DIR="$selected"
  elif [[ -n "${XCODE_APP:-}" && -d "$XCODE_APP/Contents/Developer/Platforms/iPhoneOS.platform" ]]; then
    export DEVELOPER_DIR="$XCODE_APP/Contents/Developer"
  elif [[ -d "/Applications/Xcode.app/Contents/Developer/Platforms/iPhoneOS.platform" ]]; then
    export DEVELOPER_DIR="/Applications/Xcode.app/Contents/Developer"
  fi
fi

if [[ -z "${DEVELOPER_DIR:-}" || ! -d "$DEVELOPER_DIR/Platforms/iPhoneOS.platform" ]]; then
  echo 'A full Xcode installation with the iOS SDK must be selected before this build.' >&2
  exit 2
fi

list_devices() {
  local json="${TMPDIR:-/tmp}/audiowire-ios-devices-$$.json"
  xcrun devicectl list devices --json-output "$json" </dev/null >/dev/null 2>&1 || { rm -f "$json"; return 0; }
  /usr/bin/python3 - "$json" <<'PY'
import json, sys
with open(sys.argv[1]) as f:
    data = json.load(f)
for d in data.get("result", {}).get("devices", []):
    hw = d.get("hardwareProperties", {})
    conn = d.get("connectionProperties", {})
    if hw.get("platform") != "iOS":
        continue
    if hw.get("reality") == "simulated" or conn.get("transportType") == "sameMachine":
        continue
    if conn.get("tunnelState") == "unavailable":
        continue
    print("%s\t%s\t%s" % (d.get("identifier", ""), d.get("deviceProperties", {}).get("name", "iPhone"), hw.get("udid", "")))
PY
  rm -f "$json"
}

resolve_device() {
  local found count
  found="$(list_devices)"
  if [[ -n "${DEVICE:-}" ]]; then
    found="$(printf '%s\n' "$found" | awk -F '\t' -v id="$DEVICE" '$1 == id || $3 == id')"
  fi
  count="$(printf '%s' "$found" | grep -c . || true)"
  if [[ "$count" -eq 0 ]]; then
    echo 'No reachable iPhone found. Unlock it on the same Wi-Fi (or plug it in via USB) and retry.' >&2
    exit 1
  fi
  if [[ "$count" -gt 1 ]]; then
    echo 'Multiple iPhones found; set DEVICE=<identifier>:' >&2
    printf '%s\n' "$found" | cut -f1,2 >&2
    exit 1
  fi
  printf '%s' "$found"
}

build_target() {
  local kind="$1"
  local team="${2:-}"
  local sdk arch signing=() build_signing=() build_dir
  if [[ "$kind" == "simulator" ]]; then
    sdk=iphonesimulator
    arch="${AUDIOWIRE_IOS_ARCH:-$(uname -m)}"
    signing=(-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO)
    build_signing=(CODE_SIGNING_ALLOWED=NO)
    build_dir="$root/build/ios-simulator"
  else
    sdk=iphoneos
    arch=arm64
    signing=(
      "-DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=$team"
      "-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE=Automatic"
      "-DAUDIOWIRE_BUNDLE_ID=$bundle_id"
    )
    build_signing=(-allowProvisioningUpdates -allowProvisioningDeviceRegistration)
    if [[ -n "${DEVICE_UDID:-}" ]]; then
      build_signing+=(-destination "platform=iOS,id=$DEVICE_UDID")
    fi
    build_dir="$root/build/ios-device"
  fi
  xcodebuild -version
  cmake -S "$root" -B "$build_dir" -G Xcode -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 "-DCMAKE_OSX_SYSROOT=$sdk" \
    "-DCMAKE_OSX_ARCHITECTURES=$arch" -DAUDIOWIRE_BUILD_TESTS=OFF "${signing[@]}"
  cmake --build "$build_dir" --config Release --target AudioWire -- -sdk "$sdk" "${build_signing[@]}"
}

install_device() {
  local app=""
  for candidate in \
    "$root/build/ios-device/AudioWire_artefacts/Release/AudioWire.app" \
    "$root/build/ios-device/AudioWire_artefacts/Release-iphoneos/AudioWire.app"; do
    if [[ -d "$candidate" ]]; then
      app="$candidate"
      break
    fi
  done
  if [[ -z "$app" ]]; then
    echo "Built app not found under $root/build/ios-device/AudioWire_artefacts/. Run device build first." >&2
    exit 1
  fi
  local dev target name
  dev="$(resolve_device)"
  target="$(printf '%s' "$dev" | cut -f1)"
  name="$(printf '%s' "$dev" | cut -f2)"
  echo "Installing $app onto $name ($target)..."
  xcrun devicectl device install app --device "$target" "$app"
  echo "Launching $bundle_id on $name..."
  xcrun devicectl device process launch --device "$target" "$bundle_id" || echo "Installed. Open AudioWire from the Home Screen."
}

case "$mode" in
  simulator)
    build_target simulator
    ;;
  device)
    if [[ $# -ne 2 || -z "$2" ]]; then
      echo 'Usage: scripts/build-ios.sh device APPLE_DEVELOPMENT_TEAM_ID' >&2
      exit 2
    fi
    if dev="$(resolve_device 2>/dev/null)"; then
      DEVICE_UDID="$(printf '%s' "$dev" | cut -f3)"
    fi
    build_target device "$2"
    ;;
  install)
    install_device
    ;;
  device-install)
    if [[ $# -ne 2 || -z "$2" ]]; then
      echo 'Usage: scripts/build-ios.sh device-install APPLE_DEVELOPMENT_TEAM_ID' >&2
      exit 2
    fi
    dev="$(resolve_device)"
    DEVICE_UDID="$(printf '%s' "$dev" | cut -f3)"
    build_target device "$2"
    install_device
    ;;
  *)
    echo 'Usage: scripts/build-ios.sh [simulator | device TEAM_ID | install | device-install TEAM_ID]' >&2
    exit 2
    ;;
esac
