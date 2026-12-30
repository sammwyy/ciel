# Drivers built for ARCH=x86, relative to kernel/drivers/.
#
# Every architecture lists the drivers it can use in its own
# kernel/arch/<ARCH>/drivers.mk. A driver that depends on x86 port I/O or on
# PC-only hardware (i8042, VGA text, PC speaker, ISA ATA) is simply left out
# of another architecture's list.
ARCH_DRIVERS := \
    audio/audio.c \
    audio/ac97-intel.c \
    audio/es137x.c \
    audio/hda.c \
    audio/speaker.c \
    block/ata.c \
    block/ahci.c \
    block/sdhci.c \
    block/virtio_blk.c \
    bus/pci.c \
    bus/isa.c \
    char/serial.c \
    char/tpm2.c \
    char/tpm_session.c \
    char/virtio_rng.c \
    input/keyboard.c \
    input/mouse.c \
    net/e1000.c \
    net/pcnet.c \
    net/realtek.c \
    usb/uhci.c \
    usb/ohci.c \
    usb/ehci.c \
    usb/xhci.c \
    usb/usb.c \
    usb/usb_msc.c \
    video/bochs_dispi.c \
    video/guest.c \
    video/vmware.c \
    video/svga.c \
    video/vbva.c \
    video/virtio_gpu.c \
    video/vga_text.c
