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

# X.509 validity intervals use the UTC hardware clock.
args=(
    -cdrom "$ISO"
    -boot order=d
    -m "$MEM"
    -smp "${CPUS:-1}"
    -machine "pc,pcspk-audiodev=ciel-audio"
    -rtc base=utc
    -name "Ciel"
    -audiodev "$AUDIODEV"
    -device AC97,audiodev=ciel-audio
    -netdev user,id=cielnet
    -device e1000,netdev=cielnet
    -device virtio-rng-pci,disable-modern=on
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

# QEMU's max CPU follows the host under KVM. Keep TCG available if the
# device exists but virtualization is busy or unavailable for this VM.
case ${ACCEL:-auto} in
    auto)
        if [[ -r /dev/kvm && -w /dev/kvm ]] && "$QEMU" -accel help 2>&1 | grep -qx kvm; then
            args+=(-accel kvm -accel tcg -cpu max)
        else
            args+=(-accel tcg -cpu max)
        fi ;;
    kvm) args+=(-accel kvm -cpu host) ;;
    tcg) args+=(-accel tcg -cpu max) ;;
    *) echo "ACCEL must be auto, kvm or tcg" >&2; exit 1 ;;
esac

# Keep the legacy console for unattended and VNC runs. Local windows
# benefit from explicit frame notifications instead of VGA polling.
if [[ -z ${VGA:-} ]]; then
    VGA=std
    if [[ $display == default ]] && "$QEMU" -vga help 2>&1 | grep -q '^virtio '; then
        VGA=virtio
    fi
fi
if [[ $VGA == virgl ]]; then
    if [[ $display != default ]]; then
        echo "VGA=virgl requires a local OpenGL window; use VGA=virtio instead" >&2
        exit 1
    fi
    args+=(-vga none -device virtio-vga-gl -display gtk,gl=on,zoom-to-fit=off)
else
    args+=(-vga "$VGA")
    if [[ $display == default && $VGA == virtio ]] &&
       "$QEMU" -display help 2>&1 | grep -qx gtk; then
        args+=(-display gtk,zoom-to-fit=off)
    fi
fi
if [[ $display == default && ( $VGA == virtio || $VGA == virgl || $VGA == vmware ) ]]; then
    args+=(-device usb-tablet,bus=ciel-usb.0,port=2)
fi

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
