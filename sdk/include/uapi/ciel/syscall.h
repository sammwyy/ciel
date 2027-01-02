/* Ciel syscall ABI v1: EAX number, EBX/ECX/EDX arguments, EAX result. */
#ifndef CIEL_UAPI_SYSCALL_H
#define CIEL_UAPI_SYSCALL_H

#define CIEL_SYS_EXIT  1u
#define CIEL_SYS_WRITE 2u
#define CIEL_SYS_READ  3u
#define CIEL_SYS_OPEN  4u
#define CIEL_SYS_CLOSE 5u
#define CIEL_SYS_GETPID 6u
#define CIEL_SYS_SPAWN  7u
#define CIEL_SYS_WAIT   8u
#define CIEL_SYS_READDIR 9u
#define CIEL_SYS_STAT   10u
#define CIEL_SYS_GUI_OPEN 11u
#define CIEL_SYS_GUI_PRESENT 12u
#define CIEL_SYS_GUI_EVENT 13u
#define CIEL_SYS_GUI_CLOSE 14u
#define CIEL_SYS_MKDIR 15u
#define CIEL_SYS_UNLINK 16u
#define CIEL_SYS_SYSINFO 17u
#define CIEL_SYS_IOCTL  18u
/* 19-21 reserved: superseded by PTY descriptors. */
#define CIEL_SYS_KILL 22u
#define CIEL_SYS_GUI_BLIT 23u
#define CIEL_SYS_GUI_TIMER 24u
#define CIEL_SYS_AUDIO_OPEN 25u
#define CIEL_SYS_AUDIO_WRITE 26u
#define CIEL_SYS_AUDIO_CONTROL 27u
#define CIEL_SYS_DLOPEN 28u
#define CIEL_SYS_DLSYM 29u
#define CIEL_SYS_PCM_OPEN 30u
#define CIEL_SYS_PCM_WAIT 31u
#define CIEL_SYS_DL_INIT_NEXT 32u
#define CIEL_SYS_DLCLOSE 33u
#define CIEL_SYS_DL_FINI_NEXT 34u
#define CIEL_SYS_DL_CLOSE_PREPARE 35u
#define CIEL_SYS_DL_CLOSE_FINI_NEXT 36u
#define CIEL_SYS_DLVSYM 37u
#define CIEL_SYS_GUI_SURFACE_SIZE 38u
#define CIEL_SYS_GUI_SURFACE_CONFIG 39u
#define CIEL_SYS_GUI_SURFACE_TILE 40u
#define CIEL_SYS_GUI_THEME 41u
#define CIEL_SYS_RENAME 42u
#define CIEL_SYS_COPY 43u
#define CIEL_SYS_CLIPBOARD_SET 44u
#define CIEL_SYS_CLIPBOARD_GET 45u
/* EBX fd, EDX:ECX absolute byte offset; returns EDX:EAX or -1. */
#define CIEL_SYS_SEEK 46u
#define CIEL_SYS_GUI_SURFACE_UPDATE 47u
/* icon: EBX NUL-terminated name, ECX edge in pixels (1..64), EDX buffer of
 * ECX*ECX non-premultiplied ARGB words. Returns 0, or -1 if unknown. */
#define CIEL_SYS_ICON 48u
#define CIEL_ICON_MAX 64u
/* proclist: EBX index, ECX ciel_process_info_t; 1 = filled, 0 = end. */
#define CIEL_SYS_PROCLIST 49u
/* terminate: EBX PID of any other running process (task manager). */
#define CIEL_SYS_TERMINATE 50u
/* loadinfo: EBX ciel_load_info_t. */
#define CIEL_SYS_LOADINFO 51u
/* location: kind, optional relative string, output buffer, capacity. */
#define CIEL_SYS_LOCATION 52u
/* app_info: ID or absolute bundle path, length, ciel_app_info_t. */
#define CIEL_SYS_APP_INFO 53u
#define CIEL_SYS_APP_REFRESH 54u
/* Same arguments as spawn, with a permanent app ID instead of a path. */
#define CIEL_SYS_APP_LAUNCH 55u
#define CIEL_SYS_CHDIR 56u
#define CIEL_SYS_OPENDIR 57u
#define CIEL_SYS_SYNC 58u
#define CIEL_SYS_HANDLER 59u
#define CIEL_SYS_ACTIVATION 60u
#define CIEL_SYS_MISSING_LIBRARY 61u
#define CIEL_SYS_PAIR 62u
#define CIEL_SYS_DUP 63u
#define CIEL_SYS_SPAWN_IO 64u
#define CIEL_SYS_JOB 65u
#define CIEL_SYS_TTY 66u
#define CIEL_SYS_WAIT_POLL 67u
#define CIEL_SYS_ENV 68u
#define CIEL_SYS_SESSION 69u
#define CIEL_SYS_FS_ACTION 70u
#define CIEL_SYS_NETWORK 71u
#define CIEL_SYS_GUI_CELLS 72u
#define CIEL_SYS_ARENA 73u
#define CIEL_SYS_REPLACE 74u
#define CIEL_SYS_ACCOUNT 75u
#define CIEL_SYS_WAIT_MANY 76u
#define CIEL_SYS_MESSAGE_SEND 77u
#define CIEL_SYS_MESSAGE_RECEIVE 78u
#define CIEL_SYS_SHARED_CREATE 79u
#define CIEL_SYS_SHARED_READONLY 80u
#define CIEL_SYS_SHARED_MAP 81u
#define CIEL_SYS_SHARED_UNMAP 82u
#define CIEL_SYS_SHARED_SIZE 83u
#define CIEL_SYS_PROCESS_MEMORY 84u
#define CIEL_SYS_WATCH 85u
#define CIEL_SYS_FILE_CURRENT 86u
#define CIEL_SYS_TASK_INFO 87u
#define CIEL_SYS_PCI_INFO 88u
#define CIEL_SYS_GUI_HOVER 89u
#define CIEL_SYS_READDIR_DATED 90u
#define CIEL_SYS_GUI_RESIZE 91u
#define CIEL_SYS_WALL_TIME 92u
#define CIEL_SYS_DEVICE_ENTROPY 93u
#define CIEL_SYS_GETRANDOM 94u
#define CIEL_SYS_TPM_SEAL 95u
#define CIEL_SYS_TPM_UNSEAL 96u
#define CIEL_SYS_TPM_SEAL_PCR 97u
#define CIEL_SYS_TPM_UNSEAL_PCR 98u
#define CIEL_SYS_PREVIEW 99u
#define CIEL_SYS_PUBLISH 100u
#define CIEL_SYS_MAP 101u
#define CIEL_SYS_UNMAP 102u
#define CIEL_SYS_LSEEK 103u
#define CIEL_SYS_CLOCK_MS 104u
#define CIEL_SYS_THREAD_CREATE 105u
#define CIEL_SYS_THREAD_EXIT 106u
#define CIEL_SYS_THREAD_JOIN 107u
#define CIEL_SYS_WAIT_WORD 108u
#define CIEL_SYS_WAKE_WORD 109u
#define CIEL_SYS_YIELD 110u
#define CIEL_SYS_FSTAT 111u /* fd, uint64_t *size -> CIEL_DIRENT_* */
#define CIEL_SYS_SOCKET 112u /* operation, descriptor, ciel_socket_io_t * */
#define CIEL_SYS_SIGNAL 113u /* number, handler, user dispatch entry */
#define CIEL_SYS_NOTIFY 114u /* own or child pid, number */
#define CIEL_SYS_SIGNAL_RETURN 115u
#define CIEL_SYS_SIGACTION 116u /* number, new action or NULL, old action or NULL */
#define CIEL_SYS_SIGMASK 117u /* operation, bit mask -> previous mask */
#define CIEL_SYS_RAISE 118u /* signal the calling thread */
#define CIEL_SYS_FILE_FLAGS 119u /* fd, set (0/1), flags */
#define CIEL_SYS_PREAD 120u /* fd, ciel_file_range_t */
#define CIEL_SYS_PWRITE 121u
#define CIEL_SYS_FTRUNCATE 122u /* fd, size low, size high */
#define CIEL_SYS_FILE_LOCK 123u /* fd, command, ciel_file_lock_t */
#define CIEL_SYS_FILE_INFO 124u /* path, length, ciel_file_info_t */
#define CIEL_SYS_LINK_INFO 125u
#define CIEL_SYS_FD_INFO 126u /* fd, ciel_file_info_t */
#define CIEL_SYS_RMDIR 127u
#define CIEL_SYS_TOUCH_EXISTING 128u
#define CIEL_SYS_FILE_MAP 129u /* fd, ciel_view_t */
#define CIEL_SYS_SHM_OPEN 130u /* name, flags */
#define CIEL_SYS_SHM_UNLINK 131u
#define CIEL_SYS_MSYNC 132u
#define CIEL_SYS_MAPPING_LIMIT 133u
#define CIEL_SYS_MEMORY_BUDGET 134u /* total KiB, graphics KiB, optional ciel_budget_t */
#define CIEL_SYS_GUI_DRAG 135u /* window, operation, ciel_drag_request_t */
#define CIEL_SYS_SET_FS_BASE 136u /* calling thread; zero restores flat addressing */
#define CIEL_SYS_MPROTECT 137u /* anonymous base, bytes, CIEL_PROT_* */
#define CIEL_PROT_NONE 0u
#define CIEL_PROT_READ 1u
#define CIEL_PROT_WRITE 2u
#define CIEL_MAP_PRIVATE_WRITE 1u
#define CIEL_MAP_POPULATE 2u
#define CIEL_MAP_STACK_GUARD 4u
#define CIEL_MAP_NO_ACCESS 8u
#define CIEL_ARENA_MAX 262144u

#define CIEL_CLIPBOARD_MAX 2048u
#define CIEL_CLIPBOARD_TEXT 1u
#define CIEL_CLIPBOARD_FILE_COPY 2u
#define CIEL_CLIPBOARD_FILE_MOVE 3u

#define CIEL_IOCTL_KBD_GET_LAYOUT 0x4B01u
#define CIEL_IOCTL_FILE_SYNC 0x4601u /* flush the writable file's backing mount */
#define CIEL_IOCTL_FILE_SIZE 0x4602u /* uint64_t *, leaves the cursor unchanged */
#define CIEL_IOCTL_DISK_LIST 0x4603u /* ciel_disk_info_t * */
#define CIEL_IOCTL_DISK_ACCESS 0x4604u /* ask once; CIEL_AGAIN until answered */
#define CIEL_IOCTL_DISK_APPLY 0x4605u /* ciel_disk_request_t * */
#define CIEL_IOCTL_DISK_READ 0x4606u /* ciel_disk_io_t * */
#define CIEL_IOCTL_DISK_WRITE 0x4607u /* ciel_disk_io_t * */
#define CIEL_IOCTL_DISK_IMAGE 0x4608u /* ciel_image_t * */
#define CIEL_IOCTL_DISK_LOCK 0x4609u /* Disk Manager: device registration */
#define CIEL_IOCTL_DISK_UNLOCK 0x460Au /* end caller's operation, including cancellation */
#define CIEL_IOCTL_KBD_SET_LAYOUT 0x4B02u
#define CIEL_IOCTL_MOUSE_SPEED_GET 0x4D01u
#define CIEL_IOCTL_MOUSE_SPEED_SET 0x4D02u
#define CIEL_IOCTL_IDLE_GET 0x5004u /* ciel_idle_t * */
#define CIEL_IOCTL_IDLE_SET 0x5005u /* ciel_idle_t *, Settings only */
#define CIEL_IOCTL_IDLE_PREVIEW 0x5006u /* saver or CIEL_SCREEN_OFF */
#define CIEL_IOCTL_PANEL_GET 0x5007u /* ciel_panel_t *, cached */
#define CIEL_IOCTL_BRIGHTNESS 0x5008u /* one-based level, Settings only */
#define CIEL_IOCTL_POWER_GET 0x5002u
#define CIEL_IOCTL_POWER_SET 0x5003u /* plan index, Settings only */
#define CIEL_IOCTL_BATTERY_GET 0x5001u /* ciel_battery_t *, cached */
#define CIEL_IOCTL_AUDIO_GET 0x4101u
#define CIEL_IOCTL_AUDIO_SET 0x4102u
#define CIEL_IOCTL_NET_GET 0x4E01u
#define CIEL_IOCTL_NET_MANUAL 0x4E02u
#define CIEL_IOCTL_NET_DHCP 0x4E03u
#define CIEL_IOCTL_NET_PING 0x4E04u
#define CIEL_IOCTL_NET_DNS 0x4E05u
#define CIEL_IOCTL_NET_START 0x4E06u /* DHCP or diagnostics, one per process */
#define CIEL_IOCTL_NET_POLL  0x4E07u /* CIEL_AGAIN while pending */
#define CIEL_IOCTL_NET_DNS6  0x4E08u
#define CIEL_IOCTL_NET_DNS_CACHE 0x4E10u /* ciel_dns_cache_t * */
#define CIEL_IOCTL_NET_DNS_FLUSH 0x4E11u /* returns count cleared */
#define CIEL_IOCTL_NET_DNS_SET   0x4E12u /* const ciel_dns_servers_t * */
#define CIEL_IOCTL_WALLPAPER 0x5701u
#define CIEL_IOCTL_WALLPAPER_GET 0x5702u
#define CIEL_IOCTL_WINDOW_DIALOG 0x5703u /* system icon name; place beside same-app window */
#define CIEL_IOCTL_WINDOW_CONFIRM_CLOSE 0x5704u /* window handle; request rather than force close */
#define CIEL_IOCTL_THEME_GET 0x5705u
#define CIEL_IOCTL_THEME_SET 0x5706u
#define CIEL_IOCTL_THEME_PREVIEW 0x5707u /* ciel_theme_preview_t *, read only */
#define CIEL_IOCTL_PROFILE_PERSISTENT 0x5708u /* 1 = disk home, 0 = RAMFS */
#define CIEL_IOCTL_SHELL_GET 0x5709u
#define CIEL_IOCTL_SHELL_SET 0x570Au /* mask in high half, values in low half */
#define CIEL_IOCTL_WALLPAPER_IMAGE 0x570Bu /* ciel_wallpaper_t *, Settings only */
#define CIEL_IOCTL_MEDIA_GET 0x570Cu
#define CIEL_IOCTL_MEDIA_SET 0x570Du
#define CIEL_IOCTL_DISK_GENERATION 0x570Eu
#define CIEL_IOCTL_TRAY 0x570Fu /* ciel_tray_item_t *, scoped to the caller */
#define CIEL_IOCTL_UX_GET 0x5710u
#define CIEL_IOCTL_UX_SET 0x5711u /* mask in high half, values in low half */
#define CIEL_IOCTL_WINDOW_TYPE 0x5712u /* ciel_window_type_t * */
#define CIEL_IOCTL_TASKBAR_GET 0x5713u /* ciel_taskbar_layout_t * */
#define CIEL_IOCTL_TASKBAR_SET 0x5714u /* const ciel_taskbar_layout_t *, Settings only */
#define CIEL_IOCTL_DISPLAY_MODE 0x4401u
#define CIEL_IOCTL_DISPLAY_ROOMY 0x4402u
#define CIEL_IOCTL_DISPLAY_LIST 0x4403u
#define CIEL_IOCTL_DISPLAY_APPLY 0x4404u
#define CIEL_IOCTL_DISPLAY_FIT 0x4409u /* query CIEL_FIT_*; APPLY all zeros to follow host */
#define CIEL_IOCTL_DISPLAY_OPTS_GET 0x440Au /* ciel_display_opts_t * */
#define CIEL_IOCTL_DISPLAY_OPTS_SET 0x440Bu /* ciel_display_opts_t * */
#define CIEL_IOCTL_FRAME_STATS 0x4405u
#define CIEL_IOCTL_REQUEST_FRAME 0x4406u
#define CIEL_IOCTL_SCANOUT_STATS 0x4407u
#define CIEL_IOCTL_WINDOW_KEY_EDGES 0x4408u /* window handle: press/release instead of typematic */
#define CIEL_IOCTL_DISP_ACQUIRE 0x4410u /* ciel_disp_info_t * */
#define CIEL_IOCTL_DISP_RELEASE 0x4411u /* uint32_t restore_console */
#define CIEL_IOCTL_DISP_PRESENT 0x4412u /* ciel_disp_present_t * */
#define CIEL_IOCTL_DISP_INPUT 0x4413u   /* ciel_disp_input_t * */
#define CIEL_IOCTL_DISP_RESIZE 0x4414u  /* ciel_disp_resize_t * */
#define CIEL_IOCTL_DISP_POLL_WIN 0x4415u /* ciel_disp_info_t *, returns 1 on resize */
#define CIEL_IOCTL_DISP_SLEEP 0x4416u   /* uint32_t off */
#define CIEL_IOCTL_DISP_CURSOR 0x4417u  /* const ciel_disp_cursor_t * */
#define CIEL_IOCTL_DISP_GFX_BUDGET 0x4418u /* ciel_disp_gfx_budget_t * */
#define CIEL_IOCTL_DISP_SET_OPTS 0x4419u /* ciel_disp_opts_req_t * */
#define CIEL_IOCTL_IPC_BIND 0x4901u     /* const char *name -> listener fd */
#define CIEL_IOCTL_IPC_ACCEPT 0x4902u   /* int listen_fd -> server endpoint fd */
#define CIEL_IOCTL_IPC_CONNECT 0x4903u  /* const char *name -> client endpoint fd */
#define CIEL_IOCTL_EXIT_REASON 0x4904u  /* uint32_t pid -> CIEL_EXIT_* */
#define CIEL_IOCTL_KLOG 0x4905u         /* const char *line */
#define CIEL_IOCTL_CATALOG_LIST 0x4906u /* ciel_catalog_entry_t * */
#define CIEL_IOCTL_POWER_ACTION 0x4907u /* CIEL_ACTION_* */
#define CIEL_IOCTL_ACCOUNT_VERIFY 0x4908u /* const char *password -> 0 ok, -1 denied */
#define CIEL_IOCTL_RECENT_LIST 0x4909u  /* ciel_recent_entry_t * */
#define CIEL_IOCTL_RECENT_CLEAR 0x490Au /* clear recent files */
#define CIEL_IOCTL_CLIP_HIST_GET 0x490Bu /* ciel_clip_entry_t * */
#define CIEL_IOCTL_CLIP_HIST_SELECT 0x490Cu /* uint32_t index */
#define CIEL_IOCTL_CONSOLE_HANDOFF 0x490Du /* 1 = activate text console, 0 = quiet */
#define CIEL_IOCTL_KEY_HELD 0x490Eu /* (generation << 16) | scan -> 1/0 */
#define CIEL_IOCTL_KBD_FAST_REPEAT 0x490Fu /* 1 = fast, 0 = normal */
#define CIEL_IOCTL_CATALOG_REFRESH 0x4910u /* refresh catalog, returns generation */
#define CIEL_IOCTL_MEMORY_MAP 0x4911u /* ciel_memory_map_t * */
#define CIEL_IOCTL_CPU_STATS  0x4912u /* ciel_cpu_stats_t * */
#define CIEL_IOCTL_IO_STATS   0x4913u /* ciel_io_stats_t * */
#define CIEL_IOCTL_GPU_INFO   0x4914u /* ciel_gpu_info_t * */
#define CIEL_IOCTL_GPU3D_SUBMIT 0x4915u /* const ciel_gpu3d_submit_t * */
#define CIEL_KBD_US 0u
#define CIEL_KBD_ES 1u

/* i386 Linux-compatible open flag values for the implemented subset. */
#define CIEL_O_RDONLY 0u
#define CIEL_O_WRONLY 1u
#define CIEL_O_RDWR   2u
#define CIEL_O_CREAT  0x40u
#define CIEL_O_EXCL   0x80u
#define CIEL_O_TRUNC  0x200u
#define CIEL_O_APPEND 0x400u
#define CIEL_O_NONBLOCK 0x800u
/* Exclusive creation. Discard on last close unless the holder renamed it. */
#define CIEL_O_STAGED 0x10000000u

/* spawn: EBX path, ECX path length, EDX argc, ESI user argv array.
 * wait: EBX child PID, ECX optional pointer to a 32-bit exit status. */

/* Negative return values indicate syscall errors. */
#include "errors.h"

#endif /* CIEL_UAPI_SYSCALL_H */
