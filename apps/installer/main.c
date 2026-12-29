#include "setup.h"

static bool format_data(const ciel_disk_info_t *target, const ciel_image_t *plan, disk_progress_t progress)
{
    static uint8_t block[4096];
    if (plan->filesystem >= CIEL_ROOT_FAT16) {
        uint8_t uuid[16];
        uint32_t serial;
        volume_uuid(uuid, target, plan->root_start, plan->root_mib * 2048);
        memcpy(&serial, uuid, sizeof(serial));
        if (plan->filesystem == CIEL_ROOT_NTFS)
            return format_ntfs(target, plan->root_start, (uint64_t)plan->root_mib * 2048,
                               serial, "CIEL", block);
        if (plan->filesystem == CIEL_ROOT_EXFAT)
            return format_exfat(target, plan->root_start, (uint64_t)plan->root_mib * 2048,
                                serial, NULL, block, uuid);
        return format_fat(target, plan->root_start, plan->root_mib * 2048, serial, "CIEL",
                          plan->filesystem == CIEL_ROOT_FAT32, block, uuid);
    }
    return format_ext(target, plan->root_start, plan->root_mib, "Ciel", block,
                      plan->filesystem == CIEL_ROOT_EXT4, progress);
}

int main(int argc, char **argv)
{
    return setup_main(argc, argv, format_data);
}
