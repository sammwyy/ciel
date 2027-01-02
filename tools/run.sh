#!/usr/bin/env bash
# Launch Ciel in QEMU.
#
#   tools/run.sh                 limited early-2000s PC profile (256 MiB, 1 CPU, 8 MiB VRAM)
#   tools/run.sh --high          maxed-out workstation profile (4 GiB, all cores, VirGL 3D+2D)
#   tools/run.sh --serial-stdio  serial log multiplexed onto the terminal
#   tools/run.sh --headless      no display (used by the automated tests)
#   tools/run.sh --vnc           no local window, serve the display over VNC
#
# Extra arguments are passed straight through to QEMU.

set -euo pipefail

cd "$(dirname "$0")/.."

ISO=${ISO:-build/ciel.iso}
QEMU=${QEMU:-qemu-system-i386}
USB_IMAGE=${USB_IMAGE:-build/ciel-usb.img}
USB_SOURCE=${USB_SOURCE:-build/usb-root}
AUDIODEV=${AUDIODEV:-driver=pipewire,id=ciel-audio}

if [[ ! -f $ISO ]]; then
    echo "$ISO not found - run 'make' first" >&2
    exit 1
fi

display="default"
serial="file:build/ciel-serial.log"
high=0

for arg in "$@"; do
    case "$arg" in
        --high)         high=1; shift ;;
        --serial-stdio) serial="stdio"; shift ;;
        --headless)     display="none"; shift ;;
        --vnc)          display="vnc"; shift ;;
        *) break ;;
    esac
done

if [[ $high -eq 1 ]]; then
    host_cpus=$(nproc 2>/dev/null || echo 4)
    (( host_cpus > 32 )) && host_cpus=32
    MEM=${MEM:-4096}
    CPUS=${CPUS:-$host_cpus}
    VRAM=${VRAM:-256}
    HOSTMEM=${HOSTMEM:-1073741824}
    CPU_DEFAULT=""
else
    MEM=${MEM:-256}
    CPUS=${CPUS:-1}
    VRAM=${VRAM:-8}
    HOSTMEM=${HOSTMEM:-268435456}
    CPU_DEFAULT="pentium3"
fi

USB_IMAGE="$USB_IMAGE" USB_SOURCE="$USB_SOURCE" tools/make_usb_image.sh

# X.509 validity intervals use the UTC hardware clock.
args=(
    -cdrom "$ISO"
    -boot order=d
    -m "$MEM"
    -smp "$CPUS"
    -machine "pc,pcspk-audiodev=ciel-audio"
    -rtc base=utc
    -name "$([[ $high -eq 1 ]] && echo 'Ciel (High)' || echo 'Ciel')"
    -audiodev "$AUDIODEV"
    -device AC97,audiodev=ciel-audio
    -netdev user,id=cielnet
    -device e1000,netdev=cielnet
    -device virtio-rng-pci,disable-modern=on
    -drive "file=$USB_IMAGE,if=none,id=ciel-usb-disk,format=raw"
    -device piix3-usb-uhci,id=ciel-usb
    -device usb-storage,id=ciel-storage,bus=ciel-usb.0,drive=ciel-usb-disk
)

# QEMU's max/host CPU follows the host under KVM. Keep TCG available if the
# device exists but virtualization is busy or unavailable for this VM.
cpu_model=${CPU:-$CPU_DEFAULT}
case ${ACCEL:-auto} in
    auto)
        if [[ -r /dev/kvm && -w /dev/kvm ]] && "$QEMU" -accel help 2>&1 | grep -qx kvm; then
            args+=(-accel kvm -accel tcg -cpu "${cpu_model:-max}")
        else
            args+=(-accel tcg -cpu "${cpu_model:-max}")
        fi ;;
    kvm) args+=(-accel kvm -cpu "${cpu_model:-host}") ;;
    tcg) args+=(-accel tcg -cpu "${cpu_model:-max}") ;;
    *) echo "ACCEL must be auto, kvm or tcg" >&2; exit 1 ;;
esac

# Default graphics selection:
# - `make runhigh` prefers hardware VirGL 3D + 2D (`virtio-vga-gl`) when supported.
# - `make run` keeps a classic limited early-2000s profile (8 MiB VRAM, no 3D).
if [[ -z ${VGA:-} ]]; then
    if [[ $high -eq 1 ]] && "$QEMU" -device help 2>&1 | grep -q '"virtio-vga-gl"'; then
        if [[ $display == default ]] && "$QEMU" -display help 2>&1 | grep -Eqx 'gtk|sdl'; then
            VGA=virgl
        elif [[ $display == none ]] && "$QEMU" -display help 2>&1 | grep -qx egl-headless; then
            VGA=virgl
        else
            VGA=virtio
        fi
    else
        VGA=std
        if [[ $display == default ]] && "$QEMU" -vga help 2>&1 | grep -q '^virtio '; then
            VGA=virtio
        fi
    fi
fi

# Choose a local display backend with accurate pointer scaling at any window
# size: prefer GTK with zoom-to-fit=on (QEMU's SDL2 backend passes raw window
# coordinates against surface_width/height, which desyncs clicks on resize and
# with VirGL GL scanouts). Under Wayland, GTK3's GtkGLArea flickers with
# gl=on, so route GTK through XWayland (GDK_BACKEND=x11) when DISPLAY is set.
# Override with QEMU_DISPLAY=gtk|sdl or GDK_BACKEND=wayland.
use_gtk_gl=0
pick_local_display() {
    local gl=$1
    local want=${QEMU_DISPLAY:-}
    local has_sdl=0 has_gtk=0
    "$QEMU" -display help 2>&1 | grep -qx sdl && has_sdl=1
    "$QEMU" -display help 2>&1 | grep -qx gtk && has_gtk=1
    if [[ $want == sdl ]] || { [[ -z $want ]] && [[ $has_gtk -eq 0 && $has_sdl -eq 1 ]]; }; then
        if [[ $gl -eq 1 ]]; then
            args+=(-display sdl,gl=on)
        else
            args+=(-display sdl)
        fi
        return 0
    elif [[ $want == gtk ]] || [[ $has_gtk -eq 1 ]]; then
        if [[ $gl -eq 1 ]]; then
            use_gtk_gl=1
            args+=(-display gtk,gl=on,zoom-to-fit=on)
        else
            args+=(-display gtk,zoom-to-fit=on)
        fi
        return 0
    fi
    return 1
}

if [[ $VGA == virgl ]]; then
    if [[ $display == vnc ]]; then
        echo "VGA=virgl requires an OpenGL display; use VGA=virtio for VNC" >&2
        exit 1
    fi
    args+=(-vga none -device "virtio-vga-gl,max_hostmem=$HOSTMEM")
    if [[ $display == none ]]; then
        args+=(-display egl-headless)
    elif ! pick_local_display 1; then
        echo "VGA=virgl requires SDL or GTK OpenGL support in QEMU" >&2
        exit 1
    fi
elif [[ $VGA == std ]]; then
    args+=(-vga none -device "VGA,vgamem_mb=$VRAM")
    [[ $display == default ]] && pick_local_display 0 || true
elif [[ $VGA == vmware ]]; then
    args+=(-vga none -device "vmware-svga,vgamem_mb=$VRAM")
    [[ $display == default ]] && pick_local_display 0 || true
else
    args+=(-vga "$VGA")
    [[ $display == default ]] && pick_local_display 0 || true
fi
if [[ $display == default ]]; then
    args+=(-device usb-tablet,bus=ciel-usb.0,port=2)
fi

if [[ $display == none && $VGA != virgl ]]; then
    args+=(-display none)
elif [[ $display == vnc ]]; then
    VNC=${VNC:-0.0.0.0:100}
    args+=(-display none -vnc "$VNC")
fi
args+=(-serial "$serial")

mkdir -p build
if [[ $use_gtk_gl -eq 1 && -z ${GDK_BACKEND:-} && -n ${WAYLAND_DISPLAY:-} && -n ${DISPLAY:-} ]]; then
    export GDK_BACKEND=x11
fi
echo "+ $QEMU ${args[*]} $*"
exec "$QEMU" "${args[@]}" "$@"
