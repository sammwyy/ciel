#!/usr/bin/env bash
# Launch Ciel in QEMU.
#
#   tools/run.sh                 graphical window, serial log to ciel-serial.log
#   tools/run.sh --serial-stdio  serial log multiplexed onto the terminal
#   tools/run.sh --headless      no display (used by the automated tests)
#   tools/run.sh --vnc           no local window, serve the display over VNC
#
# Extra arguments are passed straight through to QEMU.

set -euo pipefail

cd "$(dirname "$0")/.."

ISO=${ISO:-build/ciel.iso}
MEM=${MEM:-256}
QEMU=${QEMU:-qemu-system-i386}
USB_IMAGE=${USB_IMAGE:-build/ciel-usb.img}
USB_SOURCE=${USB_SOURCE:-build/usb-root}
AUDIODEV=${AUDIODEV:-driver=pipewire,id=ciel-audio}

if [[ ! -f $ISO ]]; then
    echo "$ISO not found - run 'make' first" >&2
    exit 1
fi

USB_IMAGE="$USB_IMAGE" USB_SOURCE="$USB_SOURCE" tools/make_usb_image.sh

# -vga std selects the Bochs-compatible adapter whose DISPI registers the
# Ciel graphics driver programs.  -rtc base=localtime makes the taskbar
# clock agree with the host.
args=(
    -cdrom "$ISO"
    -boot order=d
    -m "$MEM"
    -vga std
    -machine "pc,pcspk-audiodev=ciel-audio"
    -rtc base=localtime
    -name "Ciel"
    -audiodev "$AUDIODEV"
    -device AC97,audiodev=ciel-audio
    -netdev user,id=cielnet
    -device e1000,netdev=cielnet
    -drive "file=$USB_IMAGE,if=none,id=ciel-usb-disk,format=raw"
    -device piix3-usb-uhci,id=ciel-usb
    -device usb-storage,id=ciel-storage,bus=ciel-usb.0,drive=ciel-usb-disk
)

display="default"
serial="file:build/ciel-serial.log"

for arg in "$@"; do
    case "$arg" in
        --serial-stdio) serial="stdio"; shift ;;
        --headless)     display="none"; shift ;;
        --vnc)          display="vnc"; shift ;;
        *) break ;;
    esac
done

if [[ $display == none ]]; then
    args+=(-display none)
elif [[ $display == vnc ]]; then
    VNC=${VNC:-0.0.0.0:100}
    args+=(-display none -vnc "$VNC")
fi
args+=(-serial "$serial")

mkdir -p build
echo "+ $QEMU ${args[*]} $*"
exec "$QEMU" "${args[@]}" "$@"
