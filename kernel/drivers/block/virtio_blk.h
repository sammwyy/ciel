#ifndef CIEL_VIRTIO_BLK_H
#define CIEL_VIRTIO_BLK_H

#define VIRTIO_VENDOR             0x1AF4
#define VIRTIO_BLK_LEGACY         0x1001
#define VIRTIO_REQUEST_BYTES      1024
#define VIRTIO_TIMEOUT             1000000u

#define VIRTIO_STATUS_ACK          1
#define VIRTIO_STATUS_DRIVER       2
#define VIRTIO_STATUS_DRIVER_OK    4

#define VIRTIO_DESC_F_NEXT         1
#define VIRTIO_DESC_F_WRITE        2

#endif
