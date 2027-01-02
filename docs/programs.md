# Building Ciel programs

Run Make from the repository root. `make -j16 programs` builds the ring-3
targets. `make -j16` also builds the kernel and Live ISO.
The BIOS payload contains no initrd. The system tree remains on the medium.

The default build also writes `build/compile_commands.json`. The repository
configures clangd to read it, so kernel and userspace files see their own
headers even when they share names such as `<ciel/desktop.h>`.

## Source and installed paths

| Source | Build output | Path inside Ciel |
|---|---|---|
| `apps/editor/main.c` | `build/rootfs/apps/editor.app/main.elf` | `/apps/editor.app/main.elf` |
| `apps/editor/manifest` | `build/rootfs/apps/editor.app/manifest` | `/apps/editor.app/manifest` |
| `system/shell/` | `build/rootfs/system/bin/shell.elf` | `/system/bin/shell.elf` |
| `system/coreutils/` | `build/rootfs/system/bin/corebox.elf` | `/system/bin/corebox.elf` |
| `system/netutils/` | `build/rootfs/system/bin/netutils.elf` | `/system/bin/netutils.elf` |
| `libraries/libimage/bmp.c` | `build/rootfs/system/lib/libbmp.so.1` | `/system/lib/libbmp.so.1` |
| `sdk/examples/hello.c` | `build/rootfs/tests/hello.elf` | `/tests/hello.elf` (test only) |

`make` and `make run` use `build/ciel.iso`. `make build/ciel-test.iso` adds
the kernel self-test, sample media and `/tests` (probes, SDK examples and fixture libraries).
Both ISOs use explicit member lists, never a recursive copy of staging.

## Bundle layout and installation

See [Ciel packages](packages.md) for Library, pkg and external ports.

A `.app` is a real directory. A simple application needs only `manifest`
and `main.elf`. Additional executables can go in `bin/`, private libraries
in `lib/`, original resources in `assets/` and translations in `locales/`.
There is no required main executable when all entries point elsewhere.

For the global image, create `apps/<dir>/main.c` and `apps/<dir>/manifest`.
[The build](../sdk/programs.mk) discovers manifests and stages both files
in `/apps/<dir>.app`. Start with [About](../apps/about/main.c) for widgets
or [Terminal](../apps/terminal/main.c) for text cells. For additional files,
add build rules for their paths under `$(STAGE)/apps/<dir>.app/` and include
the outputs in `LIVE_FILES`, as for the Surftable assets. Installing globally
requires building the ISO or provisioning a distinct bundle under `apps/`
on the offline data image. Ordinary clients cannot write `/apps`.

Surftable is also developed as a standalone repository. When
`../surftable/manifest` exists, the ISO uses that checkout's browser, fetch
helper, manifest and portal assets. Set `SURFTABLE_DIR=apps/surftable` to
force the in-tree fallback, or point it at another checkout. The shared
reader font stays in Ciel for Document Viewer. Neither the ISO nor the SDK
build needs the standalone repository's desktop dependencies.

For a personal install, copy the complete directory into `~/.apps/` in
Ciel, then run `refresh` in the shell or call `ciel_app_refresh()`.
Repeat after a change or removal. Close running instances before changing
their bundle. Files shows hidden entries with Ctrl+H; Ctrl+Enter inspects
a bundle. Personal installs persist with a [selected EXT2 profile](guide.md#storage);
the standard ISO keeps them in RAM for this session.

## Manifest

The installed [Text Editor](../apps/editor/manifest) exports both an entry
for the desktop and the command `edit`:

```ini
[app]
id=org.ciel.editor
name=Text Editor
version=1.0.0
summary=Edit plain text files

[desktop]
exec=main.elf
icon=system:editor
category=Accessories
shortcut=1
roles=text_editor
single_instance=false

[files]
extensions=txt,md,log,conf,c,h
mime=text/plain

[commands]
edit=main.elf

[requires]
system=1.0
architecture=x86
```

Use exact `key=value` lines (LF or CRLF, at most 4096 bytes per manifest).
Blank lines and lines starting with `;` or `#` are ignored. Sections and
keys cannot repeat. Unknown keys, malformed entries and missing targets
exclude the whole bundle.

- `[app]` requires `id`, `name` and `version`; `summary` is optional. Use a
  lowercase dotted ID, independent of the visible name and directory. Each
  component starts with an ASCII letter or digit and also permits `-` and `_`.
  `org.ciel.*` is reserved for global software. A global ID takes precedence
  over the same personal ID; duplicate IDs in one scope are excluded.
- `[desktop]` requires `exec`. Without it the bundle has no graphical entry.
  `category` defaults to `Programs`. Standard desktop categories are
  `Accessories`, `Demos`, `Development`, `Games`, `Graphics`, `Internet`,
  `Multimedia`, `Office`, `System` and `Utilities` (categories appear in
  the Start menu only when at least one installed app uses them). For global
  `org.ciel.*` applications,
  `shortcut=1` requests a symlink to the bundle when the profile is first
  seeded, not a permanent icon. `refresh` never creates shortcuts.
  Use `system:<name>` from [the atlas](../desktop/icons.h) or a relative
  path to a square, uncompressed, bottom-up 24/32-bit BMP up to 64x64.
  For transparent icons, use a 32-bit V4 or V5 BMP with `BI_BITFIELDS`
  and explicit RGBA masks `00ff0000`, `0000ff00`, `000000ff`, `ff000000`.
  `BI_RGB` remains opaque. The Games bundles include their SVG sources;
  rebuild an icon with `magick -background none icon.svg -resize 48x48
  -depth 8 -type TrueColorAlpha icon.bmp`. Ordinary builds use the BMP.
  `roles` lists actions, not defaults. `single_instance` is `true`,
  `argument` or `false` (default). Neither key belongs on a CLI-only bundle.
- `[files]` requires a desktop entry and at least one of `extensions` or
  `mime`. The lists are independent. Use commas without whitespace, no
  duplicates, empty items or wildcards. Each key is at most 63 bytes.
  Roles, extensions and MIME types fold ASCII case. Extensions accept one
  optional leading dot. MIME types use `type/subtype`.
- `[commands]` maps names to executables. Names are case-sensitive, start
  with a letter or digit and may include `-`, `_`, `+` and dotted components.
  Every bundle must have a desktop entry, commands, or both.
- Internal paths are relative, with no empty, `.` or `..` components,
  backslashes or colons. Declared executables must be `.elf` files with
  supported ELF32 headers. Immutable targets defer the header probe until
  launch. The full loader checks segments at execution.
- `[requires]` is optional. Omit `system` for no minimum, `architecture`
  for any target. Supply at least one if the section is present. Compare
  one to three unsigned decimal components numerically, padding with zero:
  `1.10` is newer than `1.2`. The target must equal the build's `ARCH`
  (`x86` today). Malformed declarations reject the manifest. Well-formed
  incompatible entries retain their identity for diagnostics but are not
  candidates or runnable commands. Selecting one reports the version or
  architecture mismatch. The ELF loader still checks the actual binary.
  Do not list shared objects here: `DT_NEEDED` resolution at launch reports
  missing names, including transitive dependencies. Optional `dlopen`
  providers are not startup dependencies.

## Disk management permission

`[permissions]` accepts `disk=prompt`. This is a request, not a grant.
Only the catalog desktop executables of the factory `org.ciel.diskman`,
`org.ciel.installer` and `org.ciel.updater` bundles on the system mount
can ask. Each app shares its ELF between GUI and CLI.
They remain in ring 3. Inspection with `CIEL_IOCTL_DISK_LIST` is public;
set `index` in `ciel_disk_info_t`, starting at zero, until it returns zero.

An eligible administrator process polls `CIEL_IOCTL_DISK_ACCESS` while it
returns `CIEL_AGAIN`. Approval is captured by the desktop or physical text
console, not read from standard input. Each approval belongs to one
process and does not reserve a disk. The grant is neither passed to
children nor recorded on disk. A normal app cannot issue disk operations
by presenting a PID or copying a manifest.

`CIEL_IOCTL_DISK_APPLY` takes a snapshot and mount operation from
[disk.h](../sdk/include/uapi/ciel/disk.h). Refresh after a mutation.
`CIEL_IOCTL_DISK_READ` and `CIEL_IOCTL_DISK_WRITE` transfer up to 4096
bytes through a checked buffer using the registration, not the display
name. Protected disks reject both. Sector writes require a completely
unmounted writable disk and a working flush method. Disk Manager brackets
multi-call edits with `CIEL_IOCTL_DISK_LOCK` (device registration) and
`CIEL_IOCTL_DISK_UNLOCK`. Other processes see `CIEL_DISK_LOCKED` on the
physical disk instead of a partially written partition table. Lock and
mount changes advance `CIEL_IOCTL_DISK_GENERATION`. The legacy path-only
unmount operation is denied; shell `umount` delegates to Diskman.

Only Disk Manager has general mount and sector access. Installer and
Updater use `CIEL_IOCTL_DISK_IMAGE` to plan, begin, verify, copy files
and commit Boot. Planning does not lock the disk. Beginning an operation
reserves its target until commit, failure, explicit unlock or exit.
`CIEL_DISK_INSTALLABLE` includes mounted targets and offline installations
on a separate drive when running from Live. `CIEL_DISK_PROTECTED` still
blocks direct reads, writes and mounts of those installations. Only after verifying
the live image does the kernel check all volumes for active references,
sync them and detach them before the first destructive write. Installer's
only raw writes format the new system root. Updater has no raw access: the kernel validates
the offline layout and updates the factory trees on a private mount.
Closing the owner releases that mount; it does not undo writes.

## Documents and defaults

In Files, right-click a document and choose **Open with...**, or press
Ctrl+O. Pick an app by name and ID. Enter opens once; Ctrl+Enter remembers
the displayed extension or MIME type after a successful launch. Arrow keys
navigate pages. Settings > Defaults (Ctrl+D in Settings) shows the effective
app for six roles and lets you change or reset individual personal file
associations, including stale ones. Reset removes the override, not the app.

In Terminal, `open my notes.md` passes a single path, not shell source.
`open --with org.ciel.editor my notes.md` selects a compatible app once.
Quote paths containing shell operators in either session. VGA can resolve a request but
cannot start a window: use `desktop` first. `open` does not run an ELF
because of its suffix. Use `run ./tool.elf` or Files' **Run program**
action for explicit execution. Opening a directory requests `file_manager`;
Files itself navigates in place. Opening an installed graphical bundle
targets its own ID. Inspect it in Files with Ctrl+Enter.

The resolver uses up to 64 prefix bytes and the system's bounded
`libraries.idx` signature records, without loading decoders. It checks
`WAVE` as well as `RIFF`. A signature beats a conflicting known extension.
Fallback maps `.htm` and `.html` to `text/html`, common text, source and configuration suffixes to `text/plain`,
bmp/png/jpg/jpeg/webp to images, and wav/ogg/mp3/flac to audio. Only the last suffix counts:
`a.b.MD` and `.a.md` match `md`; `.profile`, `note.` and `README` have no
suffix and require a recognized signature. Unknown suffixes can still
match an explicit extension declaration. The resolver does not guess text
from arbitrary bytes. For unassociated documents Files checks a 512-byte
prefix for control characters, then offers an app chooser for binary data
or launches the default editor for likely text. It never previews text.

The two optional configuration files, `~/.config/defaults.conf` and
`/config/defaults.conf`, use stable IDs. Example:

```ini
[roles]
text_editor=org.ciel.editor
image_viewer=org.ciel.image_viewer
media_player=org.ciel.media_player
terminal=org.ciel.terminal
file_manager=org.ciel.explorer
web_browser=org.ciel.surftable

[extensions]
md=org.ciel.editor

[mime]
text/plain=org.ciel.editor
```

1. Check personal settings before global ones. In each scope try extension,
   MIME, then a compatible role (text editor, web browser, image viewer or media player).
   Look up role-only actions directly. A document requires a matching
   extension **or** MIME declaration; a role alone is insufficient.
   Global defaults select global installations only.
2. Ignore unavailable, incompatible or no-longer-matching IDs. Try the
   compatible factory role choices shown above, then a sole candidate.
   With several unresolved choices, Files asks and Terminal lists IDs.
   Enumeration is personal first, then global; category, name and ID order
   each group. The first item is not an implicit default.
3. After selection, report launch errors instead of trying another app.
   These are user actions, not a mechanism for privileged service discovery.
   Settings writes only personal keys, preserving unrelated lines. Each
   file is limited to 8192 bytes. Changes apply immediately, persist with a
   writable EXT2 profile, and last one session on ordinary Live boots.
   Writes are not crash-atomic; use `sync` before removing storage.

### libciel API

- `ciel_open_file(path)`, `ciel_open_with(path, id)` and
  `ciel_launch_default(role, argument)` use the same policy. Document paths
  are normalized against the caller's CWD and passed as one absolute
  `argv[1]`. `ciel_app_launch(id, argument)` remains explicit by identity.
- `ciel_handler(kind, key, index, &item)` accepts `CIEL_DOCUMENT` (path),
  `CIEL_ROLE`, `CIEL_EXTENSION` or `CIEL_MIME`. Enumerate from zero: 1
  copies a `ciel_handler_t`, 0 ends enumeration. Use `CIEL_DEFAULT_HANDLER`
  for the effective selection. `item.app` includes ID, name, scope and icon;
  `item.kind` and `item.key` identify what to remember.
- `CIEL_OTHER_APPS` enumerates available graphical applications for an
  explicit one-time `ciel_app_launch(id, path)`. It does not extend the list
  of compatible handlers, change preferences or allow automatic launch.
- `ciel_preference(index, &item)` enumerates raw personal kind/key/ID
  triples, including stale choices. `ciel_set_default(kind, key, id)` sets
  a compatible choice or resets it with `NULL`; pass a role, extension or
  MIME key, not a path. Returns zero on success. Results are copies, not
  catalog references. Refresh choices on `CIEL_GUI_HANDLERS_CHANGED`;
  the kernel revalidates even if the notification was missed.
- Negative results include `CIEL_APP_UNSUPPORTED` (no association),
  `CIEL_APP_AMBIGUOUS`, `CIEL_APP_NO_GUI`, `CIEL_APP_VERSION`,
  `CIEL_APP_ARCH`, `CIEL_APP_ELF`, `CIEL_APP_DEPENDENCY`, `CIEL_ERR_NO_MEMORY` and
  `CIEL_APP_FAILED`. Use `ciel_launch_message(result)` before another
  launch to include the missing library name.

### Activation

Launch returns **a positive child PID**, **zero for reactivation**, or a
negative error. Only wait for a positive PID. The entry's `single_instance`
policy applies even to an executable path targeting that entry, not to
different helper binaries. Settings, Task Manager, About and System
Information opt in. Terminal and Text Editor allow multiple processes.

`single_instance=argument` gives the main window and each named tool
their own process. The optional argument is a literal, case-sensitive,
nonempty key shorter than 64 bytes, not a path or a document. This mode
cannot be combined with `[files]`. For instance,
`ciel_app_launch("org.ciel.control_panel", "display")` opens or refocuses
Display without opening Settings. The same key works with `settings display`.
After opening its window, a tool can pass a system icon name to
`CIEL_IOCTL_WINDOW_DIALOG` to place its window beside another visible
window of the same app, or in the center of the workspace if opened alone.

With `single_instance=true`, declaring `[files]` commits the application
to handling `CIEL_GUI_ACTIVATE`. The first document arrives via `argv`;
later requests focus the window and leave one copied path with its owning
process, even before the first window exists. Receive it once:

```c
if (event.type == CIEL_GUI_ACTIVATE) {
    char path[CIEL_PATH_MAX];
    if (!ciel_activation(path, sizeof(path)))
        offer_document(path); /* prompt before replacing unsaved work */
}
```

An occupied slot or closing window returns `CIEL_APP_BUSY`. A single-instance
tool without a file contract refuses document arguments (`CIEL_APP_REFUSED`).
Acceptance means queued, not confirmation that decoding or editing succeeded.
An app that cannot protect unsaved work should remain multi-instance.

## Resolution and process context

The shell expands a one-word alias, then checks its built-ins. A slash selects an explicit
absolute or relative path, e.g. `./tool`, `../bin/tool.elf` or
`/volumes/Storage/tool.elf`. Otherwise look in this order:

1. `/system/bin` (protected utilities).
2. `~/.bin` (standalone personal executables).
3. Personal command exports.
4. Global command exports.

File lookup tries the exact name and then `.elf`. A tie between exports
in one scope goes to the lexicographically smallest ID. No implicit current
directory search or per-app PATH entries. Use `which NAME` for the shell's
answer; `run NAME` bypasses built-ins. A standalone executable needs no
manifest. `cd` changes the working directory inherited by child processes.

For explicit paths the shell checks the exact file against installed
user-space runners before trying the `.elf` fallback. An ELF signature
always bypasses runners. A match inserts the runner command before the
original argument vector and preserves redirections, pipelines and jobs.
Bare command lookup and the kernel's ELF-only spawn ABI are unchanged.
Files offers **Run program** for recognized files. `ciel_open_file` tries
runner recognition only when there is no matching document handler.

An `apps/<command>/runner` file installs a rule under
`/system/registry/runners/<command>`. The four lines specify `app=ID`,
`enabled=0` or `enabled=1`, `extensions=` and `magic=`. The app ID comes
only from the installed rule; the last three fields can be saved per
profile with `ciel_runner_save`. See [runner.h](../libraries/libciel/include/ciel/runner.h).
Recognition does not grant permission. The runner checks its own setting
even when invoked directly.

The catalog and multicall dispatchers expand [the same command table](../system/commands.def).
`which ls` returns `/system/bin/corebox.elf`. Pass `{"ls", "/"}` to
`ciel_spawn("ls", 2, argv)` or `{"corebox", "ls", "/"}` to `ciel_spawn("corebox", 3, argv)`.
The first word selects a function, not an identity or privilege. There is
only one installed copy of CoreBox. `/system/bin/cat.elf` and
`/system/bin/echo.elf` remain executable via lookup, not readable files.
Only the latter spelling with no arguments runs the old line-reader demo.
`ping`, `nslookup`, `ifconfig`, `wifi`, `dhcp`, `curl` and `wget`
resolve to `netutils.elf`. The same tools run as `netutils COMMAND ...`.

For the [experimental wireless adapter](live.md#rtl8821ce-wi-fi), include
`<ciel/wifi.h>` and use `ciel_ioctl(0, operation, argument)`.
`CIEL_IOCTL_WIFI_STATUS` copies a `ciel_wifi_status_t` without keys. SSIDs
are length-delimited, not C strings. `CIEL_IOCTL_WIFI_JOIN` takes a
`ciel_wifi_join_t` with the desired security mode and derived key.
`CIEL_IOCTL_WIFI_LEAVE` takes zero. Join and leave return zero on queueing,
not on link completion. Poll status for `WIFI_UP` and `CIEL_IOCTL_NET_GET`
for an IPv4 lease. Clear the request after submission.

For HTTP or verified HTTPS, include `<ciel/http.h>` and link `-lhttp`
(`-static -lhttp -ltls -lcrypto` for static builds). `ciel_http_fetch`
accepts a `ciel_http_options_t` with an absolute URL and optional body,
header and request callbacks. It returns the final status or -1, with a
borrowed error string. Each body callback receives a binary slice, without
chunk framing. Consume it before returning; nonzero cancels. Set `follow`
and a redirect budget explicitly. HTTPS cannot redirect to plaintext.
The client is synchronous and uses channel zero; do not nest transfers.
The command-line tools keep progress, path selection and staged writes
outside this library.

`ciel_http_batch` reuses a connection for the initial URL and a sequence
of single-slash origin-relative paths. No cross-origin pooling or redirects.
`ciel_http_download` can recover two interrupted fixed-length identity
responses with a strong ETag. It requires an exact 206 suffix, identical
total length and matching validator. A nonzero expansion limit opts into
gzip with checksum verification. Stage output until the whole call succeeds.

`http_post_form` sends an already URL-encoded string as
`application/x-www-form-urlencoded` with an explicit length. It never
retries the body. With redirects enabled, 301/302/303 continue as GET;
307/308 fail rather than replay a submission. Like downloads, this call
is synchronous and accepts an expansion budget for gzip responses.

`<deflate.h>` in `-ldeflate` offers streaming `deflate_encode` and
`deflate_decode` filters for raw DEFLATE, zlib and single-member gzip.
The encoder uses fixed codes and a block-local 4 KiB history; decoding
supports stored, fixed and dynamic blocks with a 32 KiB window. No preset
dictionaries. Provide a finite output budget and an EOF-delimited source.
Run `python3 tests/host/deflate_test.py` for host interoperability checks.
The previous `<ciel/deflate.h>` forwards to the same declarations. Relink
clients that expected the filters in `libciel.so.1`: HTTP and PNG now
depend on `libdeflate.so.1` directly.

`ciel_http_ranges(&options, ranges, count, &error)` sends one GET per
inclusive 32-bit interval of the same URL. The body callback receives the
requested slices in order. Each must be an identity-encoded 206 with matching
Content-Range and Content-Length. Multiple requests require the same strong
ETag and total size; the client sends If-Range and reuses the HTTP/1.1
connection when possible. It closes the connection when the batch ends.
Discard all partial output unless the final result is 206. This is not a
general connection pool or a multipart response parser.

For IPv4, use `<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>` and
`<netdb.h>`. `getaddrinfo` resolves IPv4 literals, localhost and DNS A
records (up to 63 bytes of host name) with numeric services, `http` and
`https`. It returns a list owned by `freeaddrinfo`. Use network byte order
in `sockaddr_in`; libc converts to Ciel's numeric endpoints.

`AF_INET6` sockets have their own port space and use `sockaddr_in6`.
`inet_pton`, `inet_ntop` and `getaddrinfo` support numeric IPv6, and explicit
`AF_INET6` resolves `localhost` to `::1` and queries AAAA. When no IPv4
resolver is configured the worker discovers one IPv6 recursive server
via the router's RDNSS option and uses UDP/IPv6 until its lifetime expires.
A and AAAA share four cache entries, keyed by
server, name and type. Unspecified-family hostnames still use IPv4.
With one Ethernet device Ciel derives a `fe80::/64` address from
the MAC (modified EUI-64); scope 0 or 1 selects that link. The kernel uses
solicited-node discovery and a one-neighbor cache. The E1000 driver accepts
the solicited-node and all-nodes multicast groups. IPv6 sockets trigger
router solicitation. One autonomous /64 prefix and one default router
are supported. A new SLAAC address stays tentative for a one-second
duplicate probe. A first connect can return `ENETUNREACH` until discovery
completes. No dual-stack mapping, fragmentation, extension headers,
privacy addresses, DHCPv6 or public multicast API. `libhttp` and `libtls`
use sockets and try AAAA if the IPv4 dial fails. `<ciel/transport.h>`
exposes the same `ciel_stream_dial("host:port")` helper. It returns an
ordinary descriptor with five-second I/O timeouts or a negative Ciel error.
Use `[fd00::2]:443` as the TLS endpoint to force a particular IPv6 route.
The DNS name for SNI and certificate validation is independent of the route.

`SOCK_DGRAM` and `SOCK_STREAM` are ordinary descriptors for `dup`, `poll`,
`read`, `write`, `fstat` and `close`. Use `bind` and `recvfrom` for UDP,
or `bind`, `listen` and `accept` for TCP. `connect` supports both. `send`
queues data; handle partial writes and check `recv` for EOF. `MSG_DONTWAIT`
is per call, `MSG_PEEK` does not consume data. A blocked socket call parks
only its caller. `127.0.0.1` and `::1` work without an Ethernet adapter.

Use `SOCK_NONBLOCK` at creation or set `O_NONBLOCK` with `fcntl`. After
`connect` returns `EINPROGRESS`, poll for `POLLOUT` or `POLLERR`, then read
`SO_ERROR` with `getsockopt(SOL_SOCKET, ...)`. Reading clears the pending
error, not the transport failure. `SO_TYPE` and `SO_ACCEPTCONN` are also
available. Accepted sockets start in blocking mode.

`setsockopt` and `getsockopt` support `SO_RCVTIMEO` and `SO_SNDTIMEO`
with `struct timeval` from `<sys/time.h>`. Positive durations round up to
milliseconds; zero disables the timeout. Expiry returns `EAGAIN` for
send/receive and accept, or `EINPROGRESS` for a still-pending connect.
`poll` keeps its own timeout. Set integer `SO_REUSEADDR` before binding
both listeners to allow a restart while old accepted connections survive.
This does not allow competing listeners or duplicate UDP bindings.

There are 16 system-wide endpoints and eight TCP streams shared with
native downloads. The listen backlog is at most four. UDP queues at most
four datagrams per socket, each at most 1472 bytes on IPv4 or 1452 on IPv6.
TCP sockets retain one write of at most 4096 bytes (1024-byte fallback
under pressure). The sender starts at two segments, slides on cumulative
ACKs, grows more slowly above its threshold, and reduces the congestion
window to one segment on timeout. The same buffer backs retransmission.
Three duplicate ACKs trigger fast retransmit; a partial ACK during
recovery retransmits the next gap. Zero-window probes are separate from
loss recovery. Active closes retain the tuple and final ACK for 60 seconds
without the receive ring. This bounded TIME_WAIT cache keeps at most 32
entries, replacing the oldest under load. Up to three disjoint ranges
of out-of-order payload share the receive ring. Socket streams negotiate
SACK and report these ranges. The sender tracks all reported bytes of
the queued write in a lazy 512-byte scoreboard, repairs disjoint holes
without waiting for partial ACKs and clears the scoreboard on timeout.
This is not full RFC 6675 pipe estimation. Window scaling accepts peer
shifts up to 14 and advertises zero locally for the small ring.
Data timeouts start at 400 ms and adapt to smoothed RTT and
variation (200-3000 ms before backoff). Retransmissions cancel ambiguous
RTT samples. Legacy `CIEL_NET_*` HTTP jobs still use IPv4 and send one
segment at a time. UDP port 49152 on both families, IPv4 UDP port 68 and
IPv4 TCP ports above 49152 are reserved for native
services. For TCP, `shutdown(SHUT_WR)` queues FIN after outstanding data
and leaves the socket readable. `SHUT_RD` discards input and `SHUT_RDWR`
closes both directions.

For a raw HTTP response, call `ciel_network(CIEL_NET_GET, host, path, block)`
or use `CIEL_NET_HEAD`. Supply a `CIEL_NET_BLOCK` byte buffer. The return
value is a byte count, not a string length. Repeat with `CIEL_NET_READ`
until zero (EOF) or a negative error; `CIEL_NET_CLOSE` ends a response
early. Each process has its own default HTTP stream.
The worker sleeps during network waits and returns to the scheduler;
closing the owning process cancels its requests. The text-only legacy
`CIEL_NET_HTTP` operation is not used by the download tools.

To send a User-Agent, start with `ciel_http_request(method, host, path,
agent, block)` instead. Use `CIEL_NET_GET` or `CIEL_NET_HEAD` and 1-63
printable ASCII bytes. The worker receives a copy, not a userspace pointer.
Continue with the same `CIEL_NET_READ` and `CIEL_NET_CLOSE` operations.

For binary protocols, `ciel_tcp_connect("host:port")` opens the same
default stream. Loop on `ciel_tcp_send(bytes, length)` for
short sends. Use `CIEL_NET_READ` and `CIEL_NET_CLOSE` as above. The kernel
copies outgoing segments before suspending the caller.

Use `ciel_tcp_dial(channel, endpoint)`, `ciel_tcp_write(channel, data, n)`,
`ciel_tcp_read(channel, block)` and `ciel_tcp_close(channel)` for independent
IPv4 streams. Channels 0-3 are process-local, not file descriptors. Zero is
also used by the legacy kernel HTTP jobs. Each read needs `CIEL_NET_BLOCK`
bytes; writes may return short counts. Close before reusing a channel.
Eight live streams share one worker. Each allocates a 16 KiB receive ring
with a 4 KiB fallback under memory pressure. A read may drain buffered
data on the BSP while the worker is idle. The worker handles TCP state,
including the final drain and receive-window update. The caller still
provides only `CIEL_NET_BLOCK` bytes.
Waiting reads yield to other jobs. DNS, connect and send still run serially.
DNS caches four positive A/AAAA answers for the shorter of five minutes and
the minimum TTL along the matching CNAME chain, keyed by resolver, type and name.

For random bytes, uniform integers, SHA-256, HMAC and secret handling,
include `<ciel/crypto.h>` and link `-lcrypto`. See the
[libcrypto example and error contract](../libraries/libcrypto/README.md).
No TLS client, certificates or network connection are required.

For TLS, include `<ciel/tls_client.h>` and link `-ltls -lcrypto`
([build and CA details](../libraries/libtls/README.md)).
`ciel_tls_open(&tls, "files.test", "files.test:443", NULL)` verifies the
peer against system roots before returning success. A non-null last argument
names a single private PEM CA **instead of** the public roots. The second
argument is the expected DNS identity, even when routing to an IP address.
`ciel_tls_write` sends the entire buffer on success (zero); `ciel_tls_read`
returns bytes, zero on authenticated EOF, or a negative error. Use
`ciel_tls_error` for diagnostics and `ciel_tls_close` to release the mapping
and transport. The TLS 1.3/1.2 client uses UTC from `ciel_wall_time(&unix_seconds)`
and shares libcrypto's kernel generator (RDSEED, RDRAND, trusted VirtIO-RNG
or TPM 2.0 FIFO/CRB). The minimal profile supports only TLS 1.2 via static BearSSL.
The client does not perform online revocation checks.

To publish a new file only on success, open a fresh temporary name in the
destination directory with `CIEL_O_WRONLY | CIEL_O_STAGED`. Write in blocks.
Check `ciel_ioctl(fd, CIEL_IOCTL_FILE_SYNC, 0)` before and after `ciel_rename`
while the descriptor is still open. This flushes the backing mount, not
unrelated volumes. A final flush error can mean the file is already visible
but not durable. Closing the last
reference without renaming discards the staging file, including on exit.

Use `<ciel/api.h>` with the constants in [apps.h](../sdk/include/uapi/ciel/apps.h).
Paths hold up to 511 bytes plus NUL, individual names 63 plus NUL. Path
queries return zero on success and fail rather than truncate.

```c
char path[CIEL_PATH_MAX];
if (ciel_path(CIEL_APP_BUNDLE, "assets/start.txt", path, sizeof(path)) == 0) {
    int fd = ciel_open(path);
    if (fd >= 0)
        ciel_close(fd);
}
```

- `ciel_path(kind, NULL, out, capacity)` returns a known directory, e.g.
  `CIEL_PATH_HOME`, `CIEL_PATH_DOCUMENTS`, `CIEL_PATH_DOWNLOADS`,
  `CIEL_PATH_TEMP` or `CIEL_PATH_VOLUMES`. Pass a relative member instead
  of `NULL` to append it. `CIEL_PATH_CWD` accepts ordinary paths including
  `..` and absolute paths. `ciel_chdir` changes the process directory.
- `CIEL_APP_ID` and `CIEL_APP_BUNDLE` come from the resolved executable,
  never `argv[0]`. They are unavailable outside registered bundles.
- `CIEL_APP_CONFIG`, `CIEL_APP_DATA` and `CIEL_APP_CACHE` create the
  directory `apps/<id>` under `~/.config`, `~/.data` and `~/.cache`
  respectively. `CIEL_APP_GLOBAL_CONFIG` and `CIEL_APP_GLOBAL_DATA` do
  the same under `/config` and `/data`. The optional member is not created.
  The ID keeps state independent of installation location; these paths
  are conventions, not access-control boundaries.
- `ciel_app_info(id_or_absolute_bundle, &info)` returns metadata including
  installation scope, GUI availability and an icon key for `ciel_canvas_icon`.
  `ciel_app_launch(id, optional_argument)` starts the graphical entry.
- `ciel_command_resolve(name, out, capacity)` queries external commands.
  `ciel_spawn(name_or_path, argc, argv)` resolves and starts one. See
  [activation](#activation) before calling `ciel_wait`.

## Adapting to available memory

`ciel_process_memory(pid, &info)` reports resident private and shared
user mappings in KiB, plus separate window allocations (`graphics_kib`)
and the compositor's optional copy (`cache_kib`). `ciel_task_info(pid, &task)`
returns the same counters plus the process owner's username and number
of live user threads. Task Manager shows private + graphics + cache by
default, or private only via Options. Properties shows all four counters.
Shared mappings include library code and IPC pages. Do not sum those
values across processes to estimate physical RAM: one frame may appear
in several mappings. Window allocations are already part of the kernel
heap. The display back buffer is system-wide, not a per-process charge.

`ciel_memory_budget(total_kib, graphics_kib, &budget)` queries or lowers
two inherited ceilings together. Zero leaves a ceiling unchanged, `NULL`
omits the result. New ceilings must be multiples of 4 KiB and cover current
usage. `used_kib` includes resident user pages (including shared aliases,
arena, stack, executable and libraries), compressed mappings at full size,
page tables, the process kernel stack and `graphics_kib`. The latter covers
all windows together, including pending and previous tile generations,
client buffers and disposable compositor copies. This is a logical charge,
not physical RSS: unmapped IPC objects, filesystem data, allocator overhead
and other kernel objects are not included. The defaults are three quarters
of physical memory (maximum 128 MiB) and half (maximum 64 MiB) respectively.
Children inherit the ceilings, not the parent's accumulated usage.

When a growth request approaches the reserve, Ciel sheds idle previews,
compositor copies and unused libraries before allocating. A failed arena
extension or eager mapping rolls back; a denied demand fault can terminate
the faulting process. Check all allocation results. Cancel a failed frame
with `CIEL_FRAME_CANCEL` to release its unpublished tiles.

`ciel_pci_info(index, &info)` returns 1 per present PCI function, 0 at
the end and a negative value on error. The device's bus address, class,
vendor/device IDs and registered driver name are copied into the result.
An empty driver means no binding in the driver registry, not necessarily
that the device is unused (for example, a firmware framebuffer).

Use `ciel_widget_roomy()` before opening a window to choose between a
compact and a larger layout. The hint considers the boot profile, current
memory headroom and display width. It is not a reservation: handle failed
allocations and resize events even when the hint returns true. Do not
duplicate RAM thresholds in individual applications.

## Descriptors and sessions

`ciel_spawn` shares only 0, 1 and 2. `ciel_spawn_io` instead takes three
simultaneous source descriptors in the parent; `-1` closes that slot in the
child. No other handles cross the boundary. `ciel_dup(fd, -1)` selects a free
slot starting at 3; `ciel_dup(fd, target)` replaces a slot, including 0-2.
Each process has 16 slots. Duplicates and inherited handles share the open
position, flags and lifetime, unlike independent opens. Close unused endpoints
even on errors. For example, this drains the child's output before waiting:

```c
int list_root(void)
{
    int p[2], status;
    if (ciel_pipe(p))
        return -1;
    const char *args[] = {"ls", "/"};
    ciel_spawn_io_t io = {{-1, p[1], 2}, -1};
    int pid = ciel_spawn_io("ls", 2, args, &io);
    ciel_close(p[1]);
    char buf[256];
    int n = 0;
    while (pid > 0 && (n = ciel_read(p[0], buf, sizeof(buf))) > 0) {
        /* Consume exactly n bytes. No implicit NUL. */
    }
    ciel_close(p[0]);
    if (pid <= 0 || ciel_wait(pid, &status) != pid || n < 0)
        return -1;
    return status;
}
```

`ciel_wait_many(items, count, timeout_ms)` waits for up to `CIEL_WAIT_MAX`
sources. Use `0` to poll, `CIEL_WAIT_FOREVER` to block without a deadline,
or a positive millisecond timeout. A finite wait with zero sources sleeps.
The return value is the number of ready items, zero on timeout or a negative
error. Each item's `ready` mask is replaced on success. Waiting consumes
neither bytes, child exit status nor window events.

| Kind | Handle | Requested events |
|---|---|---|
| `CIEL_WAIT_FD` | File, pipe, PTY, message endpoint or directory watch | `CIEL_READABLE`, `CIEL_WRITABLE` or both, subject to access mode |
| `CIEL_WAIT_PROCESS` | Child PID | `CIEL_EXITED` |
| `CIEL_WAIT_WINDOW` | Owned window | `CIEL_EVENT` |
| `CIEL_WAIT_TIMER` | Milliseconds from call entry | `CIEL_EXPIRED` |

Readiness is level-triggered. Regular files are ready for their open access
mode, including at EOF. A closed peer also reports `CIEL_HANGUP`; read
buffered data before treating the stream as finished. A timer restarts on
each call. See [Terminal](../apps/terminal/main.c) for a working event loop.

`ciel_channel_create(pair)` returns two bidirectional message endpoints.
Pass an endpoint to a child using `ciel_spawn_io`, then close the unused
copy. `ciel_message_send(fd, &msg)` queues one packet and returns zero.
Set `size` to the byte count (0-256) and `descriptor` to `-1` unless
attaching an open descriptor. An attachment shares the open description,
including its current offset. Message endpoints cannot be attached to
messages. Each direction queues up to four packets.

`ciel_message_receive(fd, &msg)` returns 1 for a packet or 0 after the peer
closes and the queue drains. `sender_pid` and `sender_uid` come from the
kernel. An attachment gets a new local descriptor; close it after use.
If no slot is free, the packet stays queued. A full send or empty receive
returns `CIEL_AGAIN`; use `CIEL_WAIT_FD` to wait for space or data.
See the [two-process example](../tests/userspace/ipcprobe.c).

For larger payloads, create a zero-filled region and pass its descriptor:

```c
int send_page(int endpoint)
{
    int fd = ciel_shared_create(4096);
    if (fd < 0)
        return fd;
    unsigned char *data = ciel_shared_map(fd, CIEL_MAP_READ | CIEL_MAP_WRITE);
    int view = data ? ciel_shared_readonly(fd) : CIEL_ERR_NO_MEMORY;
    ciel_close(fd);
    if (view < 0) {
        if (data)
            ciel_shared_unmap(data);
        return view;
    }
    data[0] = 42;
    ciel_message_t msg = { .descriptor = view };
    int result = ciel_message_send(endpoint, &msg);
    ciel_close(view);
    ciel_shared_unmap(data);
    return result;
}
```

To share data, send the descriptor **before** closing it. Use
`ciel_shared_readonly(fd)` to obtain a separate descriptor that cannot
create writable mappings. This restricts the recipient, not the original
writer. The recipient should check `ciel_shared_size(fd)` before mapping
and synchronize access with messages; the mapping is not a snapshot.
`ciel_shared_unmap` takes the exact address returned by `ciel_shared_map`.
Unmapping does not close a descriptor. Process exit releases both.

The `ciel_shared_map` limit is 64 KiB per process, rounded up to
4 KiB pages per mapping. The last page is fully accessible, including
padding. Use a separate region for data that must not be shared.

`ciel_pipe` returns reader then writer. The 4096-byte ring blocks on empty
or full, allows short transfers and delivers EOF after the last writer and
all queued bytes are gone. Losing all readers wakes writers with
`CIEL_BROKEN_PIPE`. `ciel_pty` returns a nonblocking master (`CIEL_AGAIN`
when unavailable) and a terminal endpoint. See [Terminal](../apps/terminal/main.c)
for `CIEL_GUI_OUTPUT`, partial writes, and spawning the shell with all
three slots bound to the terminal. `ciel_tty` uses `CIEL_TTY_SIZE` and
master-only `CIEL_TTY_RESIZE` with `(rows << 16) | columns`. Cooked mode
echoes and edits a line, with Ctrl+D for EOF at the start of a line.
`CIEL_TTY_RAW` disables that editing and echo; `CIEL_TTY_COOKED` restores
them. Ctrl+C and Ctrl+Z still target the foreground group.

`openpty` returns anonymous master/slave descriptors (pass a null name).
Use `isatty`, `TIOCGWINSZ` and master-only `TIOCSWINSZ` for geometry.
`tcgetattr` and `tcsetattr` control canonical lines, echo and signal keys
independently. `cfmakeraw` disables all three. Control characters are fixed;
noncanonical input supports `VMIN` and `VTIME` (deciseconds). A nonzero
timer starts with the read if `VMIN=0`, or after the first byte otherwise.
`O_NONBLOCK` takes precedence. `tcdrain`, `TCSADRAIN` and `TCSAFLUSH` wait
for PTY output to be consumed. `tcflush` can discard input, output or both.
Input translation supports `ICRNL`, `INLCR`, `IGNCR` and `ISTRIP`. Ctrl+U
discards the current canonical line. `ECHONL` echoes canonical newlines even
when echo is disabled. `NOFLSH` preserves queued input on signal keys.
Unsupported modes return `ENOTSUP` instead of silently dropping flags.

The VGA console and Terminal use the same streaming VT decoder. It handles
cursor movement (`A` through `G`, `H`, `f`, `d`), save/restore (`s`/`u`
or `ESC 7`/`ESC 8`), visibility (`?25h`/`?25l`), erasure (`J`, `K`, `X`)
and 16-color SGR with bold and reverse video. Use `CSI top;bottom r` for
scrolling margins, `L`/`M` to insert/delete lines, `S`/`T` to scroll and
`ESC D`/`ESC M` for index/reverse index. `?1049h` switches to a blank
alternate screen on demand; `?1049l` restores the primary screen and
cursor. Interactive shells default `TERM` to `ciel`. Compile the SDK entry
with `tic -o <directory> sdk/ciel.terminfo` for a port's terminfo database.
Erasing the display does not home the cursor; use `ESC [ 2 J` followed by
`ESC [ H`. Unsupported control
strings are consumed without rendering their payload. This is not a full
xterm or VT100 implementation.

Group `-1` inherits. The interactive session owner calls
`ciel_job(CIEL_JOB_SESSION, 0)` once, then spawns group `0` to hold a new
leader, or uses its positive PID to join more stages before releasing them
with `CIEL_JOB_FG` or `CIEL_JOB_BG`. `CIEL_JOB_PROMPT` restores the prompt.
`ciel_wait_poll` returns zero for an unfinished child. Both wait variants
return the collected PID, `CIEL_STOPPED` for a suspended child of the session
owner or an error for a non-child. The shell waits for every stage; the last
one supplies `$?`. Closing the master hangs up the session. `open` and
explicit application launches use a separate console, not a pipeline writer.

`ciel_environment(block, capacity, 0)` returns the byte count of the inherited
NUL-terminated `NAME=value` entries. Mode 1 replaces the block (1024 bytes
maximum). `export` and `unset` update the copy for future command children.
Aliases and history stay in the interactive shell. See [shell usage](guide.md#shell).

`ciel_account(CIEL_CURRENT_USER, &record)` returns 1 for the calling
process's `ciel_user_t` (UID, primary GID, username, display name, flags).
Start at index 0 and advance to enumerate accounts until 0; negative means
failure. `CIEL_ACCOUNT_DISABLED` indicates a disabled account and
`CIEL_ACCOUNT_DEMO` identifies the built-in Live user. No API returns
passwords, salts or verifiers. `ciel_get_user()`, `ciel_get_home()`,
`ciel_get_config_dir()`, `ciel_get_data_dir()` and `ciel_get_cache_dir()`
return process-local strings or NULL. Personal state roots are `~/.config`,
`~/.data` and `~/.cache`; prefer `CIEL_APP_*` for bundle-specific state.
The user GID is unrelated to a foreground/background job group. Environment
variables are convenient display values, not credentials.

## Files and directories

Check `result < 0`, not `result == -1`. Filesystem failures use
`<ciel/errors.h>` (for example `CIEL_ERR_NOT_FOUND`, `CIEL_ERR_READ_ONLY`,
`CIEL_ERR_ACCESS`, `CIEL_ERR_BUSY`, `CIEL_ERR_NO_SPACE`, `CIEL_ERR_IO`).
Pass the negative value directly to `ciel_strerror`. There is no global
errno. Job control and launch results keep their separate meanings.
Existing syscall numbers are unchanged; older clients testing for exactly
`-1` on file errors should be rebuilt with the new checks.

`ciel_replace_file(path, expected, data, size)` writes up to 256 KiB
in one request. Use `-1` for exclusive creation or keep the descriptor
used to read the existing file open until saving. A different destination
or stale version fails rather than overwriting another edit. A successful
save returns 0; a negative result must not be treated as a completed save.
Replacement is supported on RAMFS and writable EXT2, not FAT. No filesystem
guarantees recovery from a power failure during metadata changes.

For larger outputs, create a private temporary file in the same directory
using `CIEL_O_STAGED` with `CIEL_O_WRONLY` or `CIEL_O_RDWR`. Stream into
it and call `ciel_publish_file(path, expected, staged)`. Use the same
revision rules as `ciel_replace_file`. Success consumes `staged`; on error
close it to discard the temporary file. Do not share the descriptor or
open the temporary file elsewhere. A replacement swaps storage rather than
copying the output into the application arena. Call `ciel_sync()` to
flush the final directory changes before reporting durable completion.

`ciel_file_current(path, expected)` returns 1 if the path still refers to
the opened version, 0 if it changed or disappeared, or a negative error.
For `expected == -1` it returns 1 if the path is absent. This check is
advisory: use `ciel_replace_file` with the same descriptor to check again
at save time, not a separate truncate and write.

`<ciel/document.h>` and `-ltext` provide a gap buffer with byte selections,
UTF-8 and CRLF movement, literal matching and optional undo/redo. Start
with a zeroed `ciel_document_t` and provide `.data` and `.capacity` or
a `.grow` callback. `ciel_doc_reset` adopts an initial byte count;
`ciel_doc_flatten` returns contiguous bytes, not a NUL-terminated string.

To share the process arena among multiple documents, zero a
`ciel_document_pool_t` and call `ciel_doc_attach(&pool, &slot, &doc)` on
each empty document. Keep the slots and document objects at stable
addresses. Each document can have its own history and line index. Growth
and `ciel_doc_detach(&slot)` compact the arena, so retain byte offsets,
not pointers into the text. Do not resize the arena separately.
Each document may own a `ciel_history_t` (128 changes, 8 KiB payload) and
a `ciel_line_index_t` (one checkpoint per 4 KiB up to 256 KiB). Larger
edits clear history. Neither the library nor its index owns the storage.

`ciel_doc_row_at` maps a byte position to a visual row. `ciel_doc_row`
looks up a zero-based row number; advance with `ciel_doc_row_next`.
Use the same width in cells for all three calls (zero disables wrapping).
The half-open span `[start, end)` excludes line endings. The next start
coincides with `end` on a soft break. The optional sparse index caches
row offsets for the last nonzero width and invalidates them after edits.

`ciel_doc_c_at` finds the lexical span containing a byte position, including
inside a multi-line comment. Advance with `ciel_doc_c_next(doc, token.end)`
until `doc->length`. The lexer recognizes common C keywords, quoted
literals, numbers, comments and directive lines. It does not run a
preprocessor. The caller chooses colors; the document stays unchanged.

`ciel_resize_arena(bytes)` grows or shrinks a single application-owned
region in pages up to `CIEL_ARENA_MAX`. Growth returns a stable address,
or NULL without losing the existing mapping. Size zero releases it. It
must fit in unused space at the top of the executable window. This is
not a general-purpose allocator; libraries must not resize it independently.

Use `<stdlib.h>` for `malloc`, `free`, `calloc`, `realloc`, `aligned_alloc`
and `posix_memalign`. These use independent private mappings and return
fully freed runs to the system. Heap allocation commits RAM before returning.
`<sys/mman.h>` also exposes lazy, zero-filled `MAP_PRIVATE | MAP_ANONYMOUS`
regions (`fd = -1`, offset zero, read or read/write). The address is a hint.
The separate 64 MiB virtual window uses 4 KiB pages. First access, including
kernel copy-in/out, allocates the backing frame; a user fault with no free
RAM terminates the process. `munmap` supports page-aligned subranges.
Use `MAP_PRIVATE` for ordinary readable files with page-aligned offsets.
The first access reads one page on the BSP, zero-filling a short final
page. Private readers share read-only file cache frames with other mappings.
The first store (including kernel output to the mapping) detaches a private
copy. Private writes never reach the file. The open description survives
close and unlink; this is not a snapshot of pages not yet read. A fault
beyond EOF or a failed read terminates the process. `MAP_SHARED` on
ordinary files shares resident frames across processes and descriptor I/O.
Writable views require `O_RDWR` and a writable file. Synchronize concurrent
updates with locks. Shrinking drops pages beyond EOF and clears tail padding.
Content swaps can return `EBUSY` while shared pages are resident.

Use `msync(page_aligned_address, length, MS_SYNC)` to write dirty shared
pages and wait for the device barrier. `MS_ASYNC` submits writes to the
filesystem without requesting that barrier; it can still involve I/O.
Add `MS_INVALIDATE` to drop shared pages across aliases after writeback.
`fsync` also writes mapped changes. Last unmap attempts writeback but
is **not** a durability guarantee. Under 512 KiB free, the BSP samples
page access bits and reclaims cold shared file pages, writing at most one
dirty page per pass. A bounded clock scan also discards clean private
file pages. A subsequent access reads the current file, not a snapshot.
Dirty private file pages never get discarded or written to the file.

`ciel_mapping_limit(0)` queries the per-process mapping budget in KiB.
Pass a multiple of four to lower it, also for future children. The default
is three quarters of physical RAM, capped at the mapping window. Resident
aliases and compressed pages count in full; untouched reservations do not.
This tighter mapping-only cap applies alongside `ciel_memory_budget`.
Use `MAP_POPULATE` for an up-front allocation failure rather
than risking a later failed page fault.

`make -j16 ZRAM=1` builds a separate image in `build/zram/`. Below 384 KiB
free, the BSP can pack cold private anonymous mapping pages with at most
169 runs of identical 32-bit words or a palette of up to 16 distinct
words with four-bit indices. Four slots share a physical page
reused from a victim. The pool is bounded by 64 frames and 1/32 of RAM;
it allocates nothing up front. A singleton does not save memory. Guarded
thread stacks, shared objects and poorly compressible pages stay resident.
There is no disk swap. Restoring a page still requires a free frame.

```sh
make -j16 ZRAM=1 build/zram/ciel-test.iso
python3 tests/qemu/compression_test.py build/zram/ciel-test.iso
```

`MAP_POPULATE` requests eager page-in instead. `PROT_NONE` reserves an
anonymous private guard. `mprotect` accepts a page-aligned anonymous base,
a nonzero byte length and `PROT_NONE`, `PROT_READ` or `PROT_READ | PROT_WRITE`.
The last page rounds up. Holes and file or shared views reject the whole
request without changing permissions. Fixed addresses and explicit executable
mapping requests are unsupported. The Pentium has no NX bit.

`ciel_set_fs_base(pointer)` sets the calling i386 thread's FS base to a user
address. Pass `NULL` to restore flat addressing. New threads start flat;
GS remains dedicated to the Ciel thread control block.

For named shared pages use `shm_open("/name", O_CREAT | O_RDWR, 0600)`,
`ftruncate`, then `mmap` with `MAP_SHARED`. These objects use the 64 MiB
mapping window, **not** the smaller `ciel_shared_map` region. Names are
session- and user-local, not files; the mode argument cannot grant access
to another user. `dup`, `close`, `fstat` and `shm_unlink` work independently
of active views. Shrinking a mapped object returns `EBUSY`. The system
allows 64 objects, allocating zeroed frames on first access up to one
eighth of physical memory, with a 512 KiB free-memory threshold.

`ciel_open` opens for reading. Use `ciel_open_flags` with `CIEL_O_WRONLY`
or `CIEL_O_RDWR` and optional `CIEL_O_CREAT`, `CIEL_O_TRUNC` or
`CIEL_O_APPEND` for writes. Independent opens have independent offsets;
append selects the current end on every write. Close with `ciel_close`,
including after errors. Exit releases outstanding descriptors.

- `ciel_read` and `ciel_write` return a byte count or a negative error.
  Loop on short transfers; regular files currently transfer at most 1024
  bytes per syscall. A zero read on a nonempty request means EOF.
- `ciel_seek(fd, uint64_t absolute)` returns the new `int64_t` position
  or `-1`. On i386 the offset enters in EDX:ECX and returns in EDX:EAX.
  `ciel_stat` and `ciel_readdir` use a 64-bit `ciel_dirent_t.size`.
- `ciel_symlink(target, path)` stores a path verbatim in a new RAMFS or
  EXT2 link; existing names are not overwritten. `ciel_readlink(path, buf,
  capacity)` returns its length excluding the final NUL, which must fit.
  `ciel_readdir` reports `CIEL_DIRENT_SYMLINK` without following the link.
  `ciel_stat`, file opens and document activation follow up to 16 links;
  relative targets start in the containing directory. Copy, rename and
  unlink act on the link itself. Bundle manifests and executable members
  still require direct paths. Use `CIEL_PATH_DESKTOP` for desktop links.
- `ciel_opendir(path)` opens a directory descriptor. `ciel_readdir(fd, &entry)`
  returns 1 for an entry, 0 at the end, negative on error. Close it like a
  file. Reopen to refresh after directory changes; iteration is not a snapshot.
- `ciel_readdir_dated(fd, &entry, &date)` advances the same iterator and
  returns the same status. On success `date` is a `uint32_t` in YYYYMMDD
  form or zero when unavailable. ISO 9660 and FAT use the recorded calendar
  date, EXT2 uses the inode mtime in UTC and RAM files use the session clock.
  The original directory entry layout and `ciel_readdir` ABI are unchanged.
- Rename retains file identity. Unlinking an open RAM file removes its name
  but leaves its contents accessible through the old descriptor. Mounted
  filesystems reject removing an open object; close first. For a cross-mount
  move, copy, verify the destination and only then remove the source.
- `ciel_file_size(fd, &size)` returns the open file's 64-bit size without
  re-resolving a path or changing the current offset.
- Disk writes use the kernel's bounded page cache. Do not sync on a byte
  interval. Use `CIEL_IOCTL_FILE_SYNC` when a successful operation depends
  on durability, for example before publishing a replacement.
- `ciel_sync()` requests a global flush. Check its result; `ciel_close` is
  not a durability barrier. A successful sync does not make RAM persistent.

### Directory changes

Call `ciel_watch(path)` **before** reading the initial listing. The returned
descriptor observes direct children, not the entire subtree. Wait for
`CIEL_READABLE` with `ciel_wait_many` and read one `ciel_file_event_t` at a
time using `ciel_read(fd, &event, sizeof(event))`. In a window, use
`ciel_widget_next` to wait for both sources. Check the descriptor mask
even when the function also returns a window event.

- `CIEL_WATCH_CREATE`, `CIEL_WATCH_REMOVE` and `CIEL_WATCH_MODIFY` carry
  the affected name. A rename removes the old name and adds the new one.
- Each watch buffers four events. Consecutive modifications to the same
  name can merge. Overflow replaces the queue with `CIEL_WATCH_RESCAN`:
  discard cached pages and enumerate again. Events describe VFS changes,
  not a transaction log; a save may also generate temporary names.
- `CIEL_AGAIN` means the queue is empty. EOF and `CIEL_HANGUP` mean
  the path is no longer watched: close the descriptor and resolve the
  directory again. Watches do not prevent deletion or unmount.
- `ciel_dup` and descriptor passing share a queue. Open separate watches
  for independent consumers.

## Link libraries

Define `main` and include standard headers for portable code. Include
`<ciel/api.h>` for native extensions such as window events or job control.
The SDK exposes the shared ABI under `sdk/include/uapi/ciel/`.
The startup object in `sdk/crt/` aligns the stack and enters libc in ring 3.
Library initialization runs before executable constructors, which run in
priority order before `main`. Returning from `main` or calling `exit` runs
up to 32 `atexit` handlers in reverse registration order, then executable
destructors in reverse priority order, then library finalizers. Keep any
DSO containing a registered handler loaded until exit. `_Exit`, `_exit`
and abnormal termination skip cleanup. The low-level hello example supplies
its own `_start` and calls the ABI directly.

The build links `libciel.a` and `libc.a` for programs using the startup
object. GUI programs link shared system libraries (`libui.so.1`, `libgfx.so.1`,
`libfont.so.1`, and optionally `libgl.so.1`, `libgameng.so.1`, `libarcade.so.1`,
`libpkg.so.1` and `libfsfmt.so.1`) so code pages are shared across processes.
Use `<ciel/widgets.h>` for controls, `<ciel/canvas.h>` for tile drawing,
`<font.h>` for font loading, metrics and antialiased text composition,
`<GL/gl.h>` for 3D rendering, and `<ciel/ui.h>` for text cells.

### Format libraries

Include headers, not implementation files. `#include <zip.h>` declares
Ciel's ZIP reader and writer; `-lzip` links them. Short names describe the
format, not compatibility with another operating system's ABI or an upstream
project. `libciel` remains the native system API. Format policy belongs in
libraries, not the kernel or each application. Static archives keep 4–8 MiB
images free of per-format DSO metadata and page overhead; shared libraries are
reserved for formats shared across multiple processes or discovered dynamically.

| Library | Header | Link | Model | Ciel implementation |
|---|---|---|---|---|
| `libhtml` | `<html.h>` | `-lhtml` | Static | Pull tokenizer, attributes and HTML character references |
| `libcss` | `<css.h>` | `-lcss` | Static | Bounded stylesheet parsing, selector matching and cascade |
| `libmidi` | `<midi.h>` | `-lmidi` | Static | MIDI sequencing, Sky instruments and stereo PCM mixing |
| `libxml` | `<xml.h>` | `-lxml` | Static | Incremental XML 1.0 parser (entities, CDATA, DTD rejected, zero heap) |
| `libpdf` | `<pdf.h>` | `-lpdf` | Static | PDF object index and per-page text, rectangles and raster image callbacks |
| `liboffice` | `<office.h>` | `-loffice -lzip -lxml` | Static | DOCX and ODT styled UTF-8 events and embedded picture lookup |
| `libjson` | `<json.h>` | `-ljson` | Static | Incremental RFC 8259 JSON parser and streaming writer (zero heap) |
| `libini` | `<ini.h>` | `-lini` | Static | Incremental INI/manifest parser (`INI_STRICT`) and writer |
| `libzip` | `<zip.h>` | `-lzip` | Static | STORE, DEFLATE, BZip2, LZMA, Zstd, WinZip AES-256 and legacy ZipCrypto input |
| `libtar` | `<tar.h>` | `-ltar` | Static | Streaming ustar, plain or wrapped in gzip, bzip2, XZ or Zstd |
| `libbzip2` | `<bzip2.h>` | `-lbzip2` | Static / Shared | BZh1 to BZh9, small-memory decoder (`libbzip2.so.1`) |
| `liblzma` | `<lzma.h>` | `-llzma` | Static / Shared | LZMA-Alone and XZ with LZMA2, CRC32 and CRC64 (`liblzma.so.1`) |
| `libzstd` | `<zstd.h>` | `-lzstd` | Static / Shared | RFC 8878 frames, including skippable frames and checksums (`libzstd.so.1`) |
| `libdeflate` | `<deflate.h>` | `-ldeflate` | Static / Shared | Ciel DEFLATE, zlib and gzip filters (`libdeflate.so.1`) |
| `libpng` | `<png.h>` | `-lpng` | Static | Streaming 8-bit PNG row decoder over `libdeflate` (embedded in `libimage.so.1`) |
| `libjpeg` | `<jpeg.h>` | `-ljpeg` | Static | Streaming JPEG MCU-tile decoder over `tjpgd` (embedded in `libimage.so.1`) |
| `libbmp` | `<bmp.h>` | `-lbmp` | Static / Shared | Uncompressed BMP decoder (`libbmp.so.1`) |
| `libwebp` | `<webp.h>` | `-lwebp` | Shared | WebP media provider and decoder (`libwebp.so.1`) |
| `libunicode` | `<unicode.h>` | `-lunicode` | Optional static | Generated UCD NFC/NFD normalization and extended grapheme clusters |
| `libfont` | `<font.h>` | `-lfont` | Shared | PSF2, bounded 4-bit AA TrueType rasterizer (`libfont.so.1`), RAM-cached reads, fallback bitmap font, metrics and composition |
| `libgl` | `<GL/gl.h>` | `-lgl` | Shared | OpenGL-style 3D library (`libgl.so.1`) with hardware `VirGL 3D` / `SVGA3D` backend (`CIEL_IOCTL_GPU3D_SUBMIT`, `glIsHardwareAccelerated()`, `glGetRendererString()`) and transparent CPU software fallback |
| `libmp3` | `<mp3.h>` | `-lmp3` | Shared | Ciel streaming and indexing around scalar minimp3 (`libmp3.so.1`) |
| `libcrypto` | `<crypto.h>`, `<ciel/crypto.h>` | `-lcrypto` | Static / Shared | BearSSL, Mbed TLS and Monocypher primitives and system entropy |

`pdf_open` borrows an immutable byte range, typically a read-only mapping.
Keep it alive until `pdf_close`. `pdf_pages` counts pages in page-tree
order. `pdf_render` accepts a zero-based page number and emits borrowed
`pdf_item_t` records in top-left point coordinates. Text is length-delimited
UTF-8, not NUL-terminated. Pictures carry JPEG bytes or packed RGB/gray
samples. The reader supports plain, ASCII85 and Flate streams, basic
ToUnicode maps, up to 8192 objects, 32 MiB of input, and 512 KiB of page
commands. It is not a full PDF interpreter. `PDF_PARTIAL` indicates
omitted content; discard output on negative results. A nonzero callback
return cancels rendering. The SDK wrapper supplies `libdeflate`.

`office_read(fd, emit, ctx)` streams `word/document.xml` or `content.xml`
from a seekable ZIP through `libxml`. A positive result identifies
`OFFICE_DOCX` or `OFFICE_ODT`; stage output until then. Limits are 2048
members, 32 MiB total uncompressed and 8 MiB for the main XML part.
`OFFICE_IMAGE` carries an ID or package path. Use `office_pictures` only
when needed to resolve these IDs in a second pass. Up to 16 embedded
members (384 KiB total) are retained for out-of-order relationships;
external targets are ignored. Neither library requires a GUI.

For proportional text, `<ciel/reader.h>` in `libgfx` shares the system
reader typeface between Surftable and Document Viewer. Call `reader_open`
once, measure with `reader_fit` (advance in 1/64 pixels) and draw UTF-8
runs with `reader_paint`. Missing glyphs fall back to the canvas font.

`html_next` advances a cursor through a NUL-terminated document without
allocating a DOM. `html_token_t` borrows text and attribute spans. Tags
are ASCII-folded, comments and declarations skipped, and raw elements
such as `script` and `style` delivered as a single token. `html_decode`
and `html_attribute` decode numeric and common named references into
caller buffers. This is not an HTML5 tree builder or sanitizer.

Initialize a `css_sheet_t` with a caller-owned `css_rule_t` array, its
capacity and count zero. `css_parse` consumes writable, NUL-terminated
CSS in place and copies rules into the array. `css_apply` takes a
root-to-leaf `css_element_t` path and merges matching rules into a
`css_style_t` seeded with inherited values and tag defaults. Mutable
inline declarations apply last. Supports type, class, ID, universal,
compound, descendant and comma-separated selectors, colors, backgrounds,
display, text alignment and decoration, weight, italics, preformatted
whitespace, sizes, four-sided padding and margins. `css_pixels` resolves
px, em, rem, %, vw and vh against the supplied metrics. The style also
describes flex direction, wrapping, growth and alignment, gaps and up to
12 grid tracks (px, fr, repeat and auto-fit/auto-fill with minmax),
line height, borders, vertical alignment and background tiling.
Use `css_apply_viewport` with the current content width for `min-width`,
`max-width`, `width<=` and `width>=` media queries. `css_apply` ignores
conditional rules. Hex colors accept an optional alpha component; the
returned high byte is inverse opacity. Simple `:root` variables defined
earlier in the same sheet and `var()` fallback literals are supported;
this is not a full inherited custom property implementation. Gradients
are approximated with the first and last colors of the base layer.
`css_parse_images` takes an optional URL interning callback. Resolve
relative URLs against the stylesheet location and return a nonzero
image ID or zero to skip. The callback must not retain the URL pointer.
Neither library requires the other or a GUI. See [Surftable](../apps/surftable/document.c)
for a two-pass example with 384 rules, 63 nested elements and 2048 boxes
per layout window. Rebuild static clients when changing the style structs.

Surftable passes a shared `fetch_t` and a discard-on-close staging
descriptor to a private loader in its bundle. The child streams into the
descriptor; the UI maps completed documents read-only after child exit.
Downloads and media keep the descriptor instead, without mapping the
payload or adding the document parser's trailing NUL. A save publishes
a new staged file in the destination directory after copying succeeds.
Release the mapping before closing the last stage descriptor. The history
stores URLs and offsets, not response bodies or POST data.

The bundled Reader bitmap atlas is derived from Liberation Sans and Mono
2.1.5, plus kana and selected symbols from Noto Sans CJK JP,
under the [SIL Open Font License](../apps/surftable/OFL.txt).
Regenerate it with `python3 tools/surf_font.py /path/to/sans /path/to/LiberationMono-Regular.ttf /path/to/NotoSansCJK-VF.ttc`
and Pillow; ordinary builds use the checked-in copy. The page renderer
uses 4-bit coverage and proportional advances. Native controls and the
desktop keep the system cell metrics.

TinyXML-2 is a separate C++ source-port test, not the system XML library.
Format headers use short names (`png_decode`, `jpeg_decode`, `bmp_decode`,
`webp_decode`, `ini_*`, `json_*`, `xml_*`, `font_*`, `deflate_crc32`). Rebuild clients
using the old prefixed names, including dynamic symbol lookups. The legacy
`ciel_zip_read/write` and `ciel_tar_read/write` functions remain available.
The SDK resolves archive dependencies from static libraries when needed;
add `-ldeflate -lcrypto` to share the existing DSOs:

```sh
sdk/i686-ciel-gcc tests/userspace/archives.c -Os -o build/readers.elf -lzip -ltar -ldeflate -lcrypto
readelf -d build/readers.elf
```

All filters share `<codec.h>`'s `codec_stream_t` with `ctx`, `read` and
`write` callbacks. A short read is not EOF; return zero for EOF, negative
on error. Writers return zero on success. The standalone APIs are:

- `bzip2_compress(io, level)` defaults to level 1 when passed zero (100000
  bytes per block). `bzip2_decompress(io, output_limit, workspace_limit)`
  defaults to 2560 KiB of workspace, allocated according to the input level.
- `lzma_compress(io)` and `xz_compress(io)` use 64 KiB history.
  `lzma_decompress(io, output_limit, history_limit)` and `xz_decompress`
  retain at most the requested history, even if the header advertises
  more. A match beyond that history fails. XZ checks block and stream
  framing, including the index; additional filter chains are unsupported.
- `zstd_compress(io, checksum)` uses a 64 KiB window. `zstd_decompress(io,
  output_limit, window_limit)` rejects larger frame windows than requested.
  External dictionaries are unsupported. For streams of unknown length
  from the reference CLI, use `zstd --long=20` to advertise at most 1 MiB.

Limits are bytes. Zero history/window selects 1 MiB; zero output permits
only empty output. Increase history only on machines with sufficient RAM.
The SDK headers expose the callback APIs, not upstream provider symbols.
See [provider versions and licenses](../third_party/compression.md).

`zip_read(fd, max_entries, max_payload, sink, options)` and
`tar_read(fd, max_entries, max_payload, sink)`
take the same `archive_sink_t`. Both read a regular file from offset
zero without advancing its cursor. They report each file or directory via
`entry`, followed by `data` blocks. Return nonzero from either callback to
cancel. Both quotas apply to the entire archive, including directories in
the count. TAR also bounds headers and padding separately. The readers
do not create files. Stage results until the reader returns zero; CRC or
trailer validation can fail after output. Ordinary TAR checksums protect
headers only. Neither format authenticates the publisher.

`zip_write(fd, options, source)` takes a `const zip_options_t *`, as does
`zip_read`. NULL selects unencrypted DEFLATE. Write methods are `ZIP_STORE`,
`ZIP_DEFLATE`, `ZIP_BZIP2`, `ZIP_LZMA` and `ZIP_ZSTD`. Set `.password` to
encrypt file contents with WinZip AES-256 AE-2. Filenames and metadata
remain public. Each entry requires fresh system randomness; failure to
obtain it aborts creation with `ZIP_ERR_ENTROPY`. Readers distinguish `ZIP_ERR_PASSWORD`,
`ZIP_ERR_BAD_PASSWORD` (verifier mismatch) and `ZIP_ERR_AUTH` (invalid
authentication tag). ZipCrypto is read-only, with weak password checking
and no authentication. The central directory writer is limited to 256 KiB.
`<crypto.h>` provides `aes256_ctr_init/update`, `hmac_sha1_init/update/finish`
and `pbkdf2_sha1` for compatibility. Use authenticated encryption and a
modern password KDF for new formats.

`tar_write(fd, compression, source)` accepts `TAR_COMP_NONE`, `TAR_COMP_GZIP`,
`TAR_COMP_BZIP2`, `TAR_COMP_XZ` or `TAR_COMP_ZSTD`. `tar_read` detects these
by magic. Both writers consume an `archive_source_t` from `<archive.h>`.
Use a new empty regular file, and publish it only after success. For a
single file use `archive_compress` or `archive_decompress` with the
`ARCHIVE_*` values; `archive_detect(fd)` doesn't guess LZMA-Alone.
In Archiver choose File > New archive. The native menu bar then offers
ZIP, TAR and Single file menus; Ctrl+F opens the current format group.
Use Actions to add files or folders and set a ZIP password (Ctrl+P).
Submit an empty password to remove it. F10 activates the menu bar.

Only relative paths with nonempty components shorter than `CIEL_NAME_MAX`
are accepted. Dot components, backslashes, colons, control bytes, symbolic
links and special TAR entries are rejected. The caller must handle duplicate
names, avoid following existing links and enforce its own destination policy.
The supported subset excludes ZIP64, multi-disk archives, PAX
extensions and GNU long-name records. Input and total output are 32-bit.
Check interoperability and rejected inputs with `python3 tests/host/archive_test.py`
(gzip, bzip2, xz, zstd; install `zip` and `7z` for external encryption checks).
`python3 tests/qemu/user_process_test.py --iso build/ciel-test.iso` runs the
ring-3 round trips with 8 MiB and VirtIO-RNG.

### Widget frames

A process can open multiple windows. Keep a separate view per window and
use `ciel_wait_many` with one `CIEL_WAIT_WINDOW` item per handle to dispatch
events. A blocking `ciel_gui_event` waits only on its own window. Surfaces,
timers and input queues are independent; closing one does not close siblings.
Windows are allocated on demand, subject to the owner's graphics budget
and available system memory. `ciel_load_info_t.process_max` is zero when
there is no fixed process slot limit.

Open the view before installing callbacks. For a GUI-only app,
`ciel_widget_pump` paints the initial frame, blocks for input, and drains
up to eight queued events before the next flush. Dispatch every event;
do not put drawing or blocking work in the action handler.

```c
static ciel_widget_view_t view;
if (ciel_widget_open(&view, "Volume", 300, 182) < 0)
    return 1;
int level = ciel_widget_add(&view, 0, CIEL_WIDGET_SLIDER, 1, NULL, 100, 24, 0);
ciel_widget_add(&view, 0, CIEL_WIDGET_CHECKBOX, 2, "Mute", 100, 24, 0);
ciel_widget_value(&view, level, 70, 100);
view.on_action = handle_action;
ciel_gui_event_t event;
while (ciel_widget_pump(&view, &event) == 1 && event.type != CIEL_GUI_CLOSE)
    ciel_widget_event(&view, &event);
ciel_widget_close(&view);
```

`ciel_widget_add` returns a node index; `on_action` receives the action ID.
Checkboxes and sliders update `view.nodes[index].value` before dispatch.
`ciel_widget_value` also sets a progress bar; programmatic changes do not
emit actions. Tab and Shift+Tab visit interactive nodes. Space toggles a
checkbox or activates a button. Arrows, Home and End adjust sliders.

`ciel_widget_field` supports mouse selection, Shift+arrows, Home/End and
Ctrl+A/C/X/V. Custom controls can share the same `ciel_input_edit_t` via
`ciel_input_begin`, `ciel_input_event` and `ciel_canvas_input`. Pass the
same `ciel_box_t` for drawing and hit testing. Buffers belong to the caller;
pasting takes one line and never truncates an over-capacity replacement.
For mouse presses, `CIEL_MOUSE_KEYS(event.mods)` returns keyboard modifiers.

For continuous movement, opt in once per window with
`ciel_ioctl(0, CIEL_IOCTL_WINDOW_KEY_EDGES, handle)`. Instead of typematic
repeats, each `CIEL_GUI_KEY` has a corresponding `CIEL_GUI_KEY_RELEASE`
with the original code and character. Track at most eight simultaneous
keys; clear held state on `CIEL_GUI_BLUR`. Use a window timer to move
while a key is held. Normal text input does not need this setting.

### System file dialogs

Include `<ciel/file_dialog.h>`. Use one zero-initialized request per window.
`ciel_portal_open` returns zero after launching the system picker; it
does not wait for the user. `ciel_portal_beside` starts beside a document
or in a known personal folder. The filter and initial name are copied.

```c
static ciel_file_portal_t picker;
/* In the Open action, handle a nonzero return as a launch error. */
int result = ciel_portal_open(&picker, CIEL_FILE_MULTI, directory, "mp3,flac", NULL);
```

While `picker.pid` is nonzero, call `ciel_portal_poll(&picker)` on GUI
events, including `CIEL_GUI_CHILD_EXIT`. Do not reap that child separately.
Continue servicing timers, resize and close. `CIEL_DIALOG_WAIT` means the
request is pending. On `CIEL_DIALOG_ACCEPT`, use `ciel_portal_result(&picker,
i, path, sizeof(path))` for `i < picker.selection.picked`; zero indicates
a complete absolute path. `CIEL_DIALOG_CANCEL` and negative errors return
no selection. `ciel_portal_cancel` closes the channel and waits for the
helper to exit. Results are names, not access grants or open files.

The system picker uses the same modes and controls as the embedded API.

### In-window file dialogs

Include `<ciel/file_dialog.h>` and keep one `ciel_file_dialog_t` in the
window state. This is a nonblocking libui component, not an IPC service or
an access grant. Use an absolute starting directory from `ciel_path`.

```c
static ciel_file_dialog_t picker;
/* Begin on an action, then invalidate the view. NULL filter means all files. */
int result = ciel_file_begin(&picker, CIEL_FILE_MULTI, directory, "mp3,flac", NULL);
```

On success (zero), paint `ciel_file_paint(&picker, canvas)` last. Send
input to `ciel_file_event(&picker, &view, &event)` instead of the underlying
controls. Continue handling window close, resize, timers and child events.
`CIEL_DIALOG_WAIT` keeps the dialog open; `CIEL_DIALOG_CANCEL` dismisses it.
On `CIEL_DIALOG_ACCEPT`, call `ciel_file_result(&picker, i, path, sizeof(path))`
for `i < picker.picked` before reusing the dialog. Check the return value;
zero means a complete absolute path. No file descriptor is retained.

- `CIEL_FILE_OPEN`: one file. `CIEL_FILE_MULTI`: up to 32 names in the same
  directory, including across 16-entry pages, or the current folder via
  **Use folder** (`folder_result`). Changing directories clears the picks.
- `CIEL_FILE_FOLDER`: navigate folders and accept the current one.
- `CIEL_FILE_SAVE`: pass an optional initial basename. The dialog returns
  a target, never writes data or confirms overwrite. Use `ciel_replace_file`
  with `-1` for exclusive creation or the expected source for a conditional save.

The comma-separated extension filter is case-insensitive and borrowed for
the dialog lifetime. Directories remain navigable. Ctrl+L edits the path.

### Custom drawing

For custom drawing, invalidate client coordinates with
`ciel_widget_invalidate(&view, x, y, w, h)`. The library clips to the
surface and unions requests into a 24-byte tile mask. Use `view.dirty = true`
when geometry or the entire scene changes. A full update uses the default
row/column layout or `on_layout` (see Calculator). `on_prepare` runs once
per painted frame after layout, before `on_paint` runs for each affected
tile. Prepare data here rather than reading files, enumerating devices or
scanning documents in the paint callback. Keep paint free of state changes.
`ciel_canvas_tabs`/`ciel_tab_at` share the same edge array, and
`ciel_canvas_scrollbar`/`ciel_scrollbar_position` use the same geometry.
Apps waiting for file events can still use `ciel_widget_next` with explicit
`ciel_widget_flush` after processing input.

For animation, call `ciel_widget_request_frame(&view)` and handle
`CIEL_GUI_FRAME`. The event's `code` is a millisecond timestamp. Use
unsigned differences for elapsed time, update state, invalidate the
changed area and request another tick only while animating. Requests
coalesce, pause on minimize and do not replace `ciel_gui_timer`. This is
a software clock (16/17/17 ms for 60 Hz), not a hardware vertical blank notification.

Use `ciel_widget_minimum` to change a widget's minimum dimensions.
The built-in layout reflows its siblings and descends into changed branches,
invalidating old and new bounds. Custom layouts still run on the next full
flush. List keyboard selection invalidates only the old and new rows unless
the viewport scrolls. While dragging a resize grip the window manager
previews the committed tiled image; the app gets the final resize on release.

Keep static drawing commands in a caller-owned `ciel_display_list_t`.
The command array and referenced strings must outlive replay. Check
`ciel_display_append` for capacity exhaustion. Pass the actual bounds
of each operation (16 pixels high for text, square for icons) so
`ciel_canvas_replay` can skip commands outside the tile. Editor uses
`ciel_toolbar_layout` and `ciel_toolbar_at` with one list per layout.

For long lists, `ciel_widget_list_model` takes a row count and a text
callback receiving the row index and `view.context`. The callback can
run more than once for a visible row spanning several tiles. Use
`ciel_canvas_rows` to get a half-open range for the current tile, and
`ciel_row_at` for matching hit tests. `ciel_canvas_grid` visits only
intersecting cells; `ciel_canvas_tree` takes a flattened projection of
expanded branches. The application owns sorting, expansion and loading.
See Task Manager for a grid and confirmation dialog, Explorer for tree
navigation and Settings for combo boxes and radio groups.

Use `ciel_grid_column` for headers and `ciel_grid_hit` for body cells.
Their edges and absolute row indices match `ciel_canvas_grid`; repeated
edges hide a column. `ciel_canvas_selection` uses the desktop theme.

Use `ciel_tabs_layout` with `count + 1` edges and `ciel_tabs_event` for
mouse selection and Ctrl+Tab cycling in either direction. `ciel_widget_read`,
`ciel_widget_pump` and `ciel_widget_next` reload the system palette and
mark the view dirty on `CIEL_GUI_THEME_CHANGED`, unless the view uses
`ciel_widget_theme` to override it. Pass `NULL` to drop an override and
resume following the desktop. Raw event loops must reload the palette
with `ciel_gui_theme` themselves. Its revision describes the ABI, not the
number of changes. Only the system Settings bundle can select a preset.
For previews, set `ciel_theme_preview_t.preset` and pass the structure by
address to `CIEL_IOCTL_THEME_PREVIEW` on fd 0. The returned `colors` can be
used on a local canvas without changing the session or waking other windows.

`ciel_ioctl(0, CIEL_IOCTL_PROFILE_PERSISTENT, 0)` reports the backing of
the signed-in home: 1 for disk, 0 for RAMFS, negative on error. Do not
infer this from a demo login: it can also have a disk profile. Successful
display, input, wallpaper and theme changes are recorded per user. Master
volume and mute changes are grouped for 500 ms; `ciel_sync()` also flushes
pending changes. Use the preview API for temporary colors.

`CIEL_IOCTL_DISPLAY_FIT` returns `CIEL_FIT_UNAVAILABLE`, `CIEL_FIT_FIXED`
or `CIEL_FIT_AUTO`. Pass an all-zero `ciel_display_mode_t` to
`CIEL_IOCTL_DISPLAY_APPLY` to resume following host window requests.
Applying a listed mode selects a fixed resolution instead. Automatic
changes update the current geometry without writing sizes to the profile.

For resizable panes keep a zero-initialized `ciel_split_t` per divider.
Pass mouse, blur, key and resize events to `ciel_split_event` before pane
input. Use `ciel_split_extent` for both layout and hit tests, and draw
`ciel_canvas_split` once at the end of the first pane. When the two
minimum sizes cannot fit, the first pane collapses without forgetting
its preferred size. Set `stacked` for a top/bottom split.

Raw clients call `ciel_gui_surface_update` with `CIEL_FRAME_BEGIN`, send
tiles, then `CIEL_FRAME_COMMIT`. On upload failure send `CIEL_FRAME_CANCEL`
and retry or close. Use aligned full tiles (clipped at the right/bottom
edge) to avoid read-modify-write. Outside a frame each upload is immediately
published. Windows become visible on first submission, not on open.
Outer dimensions can reach 4096x4096, clipped to the workspace. A surface
allocates slots on configuration and compressed pixels on upload. A frame
exceeding 3 MiB of encoded pixels fails even if the geometry fits; downsample
dense images rather than retrying the same frame. Grip motion is sampled
once per desktop frame and flushed on release.

### Window menus

For a window menu, register long-lived descriptors after opening the view:

```c
static const ciel_menu_item_t file[] = {
    {.label = "Save", .action = ACTION_SAVE},
    {.label = "Close", .action = ACTION_CLOSE}
};
static const ciel_menu_t menus[] = { CIEL_MENU("File", file) };
view.on_action = handle_action;
ciel_widget_menus(&view, menus, 1);
```

Leave `CIEL_MENU_HEIGHT` rows above the content. Pass input to
`ciel_widget_event(&view, &event)` first and skip app shortcuts if it
consumes the event. Flush after dispatch. The library paints the bar
and popup, tracks hover and calls `on_action` with the registered ID.
Mutable entries can set `checked` and `disabled`. Raw clients may use
`ciel_gui_hover(handle, height)` to request coalesced `CIEL_GUI_HOVER`
events in the top strip, including `(-1,-1)` on leave and `CIEL_GUI_BLUR`
on focus loss or an outside press. Zero disables tracking.
Fetch icons through `ciel_canvas_icon` so the kernel keeps the only atlas.
The compositor and `CIEL_SYS_ICON` reuse decoded bundle BMPs and scaled
atlas images. A shared, on-demand cache holds at most 16 entries and
16 KiB of pixels on compact systems (48 KiB otherwise). Bundle lookups
check the installed resource and file revision. Refresh, logout and low
memory discard cached results. Callers receive copies, never a writable
mapping of shared pixels. Arbitrary documents decoded by `libimage`
remain private to the application.

`ciel_gui_resize(handle, width, height)` requests outer window dimensions,
using the same bounds as `ciel_gui_open`. A successful resize retains the
handle and timer and sends `CIEL_GUI_RESIZE`. Query the actual client size
after workspace clipping. A refused allocation leaves the old window intact.
Call outside surface updates. `ciel_widget_menus(&view, NULL, 0)` removes
the menu bar for a compact layout. For a live status strip, set
`view.dirty_footer` to the strip height before flushing instead of repainting
the whole view.

### Notification area

Register one icon per live window with `ciel_gui_tray`. The shell copies
the item; passing the same handle again replaces it. A zeroed `icon`
selects the window icon, otherwise use a system icon name. The tooltip
defaults to the window title. Zero-initialize the structure and keep both
strings NUL-terminated. No image buffer or callback pointer crosses the ABI.

```c
ciel_tray_item_t item = {
    .handle = win, .flags = CIEL_TRAY_ANCHOR,
    .icon = "music", .tooltip = "Playback controls"
};
int registered = ciel_gui_tray(&item) == 0;
```

The normal event loop receives `CIEL_GUI_TRAY` with `code` equal to
`CIEL_GUI_MOUSE_LEFT` or `CIEL_GUI_MOUSE_RIGHT`. `x,y` are screen coordinates
of the bottom-right anchor above the taskbar. Left-click restores and focuses
the window. With `CIEL_TRAY_ANCHOR` it also places the non-maximized frame
at that anchor, clamped to the workspace. Use `CIEL_TRAY_NOTIFY` instead
to handle clicks yourself without raising the window. Right-click opens
the shell's placement menu. Set `command` to add an app-specific action;
selecting it sends `CIEL_GUI_MOUSE_RIGHT` without raising the window.
Set `flags = CIEL_TRAY_REMOVE` to unregister. Window
close and process exit remove the item automatically.

Registration can fail (negative result) for an invalid handle, flags or icon,
or when all eight app slots are occupied. Keep the application usable
without the icon. Hidden and overflow items remain available behind the
tray arrow. See Music Player for a working example.

### File drag and drop

`<ciel/api.h>` exposes one operation per pointer gesture, independent of
the clipboard. It transfers paths, not file contents or permissions.
The window manager only accepts a drag from the window that received the
left press. A release at least five pixels away can deliver an offer to
another client; same-window gestures stay local.

- Call `ciel_gui_drop_target(handle, kinds)` once to opt into
  `CIEL_DROP_FILES`, `CIEL_DROP_EXPORT` or both. Zero opts out.
- On a left press over a draggable item, `ciel_gui_drag_files(handle,
  paths, bytes)` snapshots a list of normalized absolute paths, each
  terminated with NUL, at most `CIEL_DROP_MAX` (2048) bytes total.
  For a virtual item, call `ciel_gui_drag_export(handle)` instead.
  Keep the positive ticket identifying the source selection.
- On `CIEL_GUI_DROP`, hit-test `event.x/y` in the receiving client.
  `event.code` is the ticket and `event.ch` is the offered kind.
  For files, `ciel_gui_drop_read(handle, ticket, buffer, capacity)`
  consumes the paths and returns the byte count. For an export, call
  `ciel_gui_drop_folder(handle, ticket, directory)` to request that
  the source materialize the selected item there.
- On `CIEL_GUI_DRAG_SAVE`, the **source** reads the destination directory
  with `ciel_gui_drop_read`. The desktop also uses this reply for real
  files: the directory is followed by the original file list. Allow
  `CIEL_PATH_MAX + CIEL_DROP_MAX` bytes for that case. Validate the
  destination and avoid overwriting existing files.
- Reject a gesture with `ciel_gui_drag_cancel(handle, ticket)`. Requests
  return negative errors on failure. Only the intended recipient can
  consume a response, once. Esc, another press, closing either window
  or ending the session cancels the operation. Unclaimed offers and
  replies expire after five seconds.

Explorer copies between windows or the desktop and supports dropping on
folder rows, sidebar places or the current directory. Archiver imports
paths into a new or pending archive and exports selected files or folders
from an open archive. It does not edit an existing archive in place.
`python3 tests/qemu/drop_test.py build/ciel-test.iso` exercises both
directions at 8 MiB and verifies the resulting ZIP contents in ring 3.

### Shared libraries

Shared libraries are declared in [libraries/libraries.mk](../libraries/libraries.mk).
Declare the required shared object as a prerequisite of its executable
in `sdk/programs.mk`, as Image Viewer does for `libimage.so.1`. The
linker records the library's SONAME. `DT_NEEDED` and `ciel_dlopen` accept
`libname.so[.N]` or one directory component followed by such a basename.
The directory and name allow ASCII letters, digits, hyphens and underscores;
the SONAME remains the basename. Runtime stems generated from `PUBLIC` plus
`libdl`, `libui`, `libgfx` and `libfont` resolve only from `/system/lib`, including
their versioned forms, and are rejected under subdirectories. Other dependencies search
the owning bundle's `lib/` first, then `~/.lib/` for personal catalog apps
only, then `/system/lib`. The working directory is never searched. Two bundles
can supply different files with the same SONAME.
Only test executables directly under `/tests` use `/tests/lib`.

### Native PE32 programs

The optional `org.ciel.winrun` bundle registers both `winrun` and the `exe`
file association. **Execution is off by default.** Run `winrun` without
arguments or follow **Open WinRun settings** in the disabled dialog. In
**General**, check the enable box and save with Ctrl+S. This never retries
the blocked file; open it again to run it. On a text console use
`winrun --enable` or `winrun --disable`.

Use Ctrl+Tab or click a tab to switch pages without losing edits.
**Recognition** edits the rules; **Reset rules** restores the defaults
without changing the enable box. **DLLs** lists installed bridges without
loading them. Select a DLL to see its location or use **Refresh** to rescan.
Save commits all changes; Cancel or Escape discards them.

The profile override is `runner-winrun.conf` in `CIEL_PATH_USER_CONFIG`.
Invalid overrides disable execution. In a disposable Live session changes
last until the profile is discarded. The panel accepts comma-separated
extensions (default `exe`, case insensitive) and hex prefixes of 1-16 bytes
(default `4D5A`, the MZ signature). Either match is sufficient to select
WinRun; empty fields disable that form of recognition. This does not change
the bundle's `.exe` document association or relax PE validation.

```sh
winrun --info program.exe
winrun --trace program.exe arg1 "two words"
winrun program.exe
./program.exe
./program
```

`--info` reads the headers and imports without loading dependencies or
running code, even while disabled. `--trace` reports module and symbol resolution. Execution is
native ring 3, **not a sandbox**: use trusted programs and DLLs. They run
with the same file and process access as a Ciel application. The entry point's
return value or `ExitProcess` supplies the process status.

`libpe32.a` maps an i386 PE32 image, applies `ABSOLUTE`/`HIGHLOW` base
relocations, resolves imports and protects headers and sections. It requires
page-sized or larger section alignment, and a relocation directory when the
mapping differs from the preferred address. The demand-paged stack follows
`SizeOfStackReserve` (minimum 256 KiB, maximum 8 MiB) with a guard page.
FS points to a minimal TEB with a PEB and 64 TLS slots.

To supply `Example.dll`, build an i386 Ciel DSO with SONAME `libexample.so.1`
and install it under `system/lib/win/` in the image. The loader folds case,
strips `.dll` and tries `win/libexample.so.1`, then `win/libexample.so`.
Normal library search rules apply: the factory bundle does **not** search
`~/.lib/win`. Export `ciel_win_resolve` and optionally `ciel_win_init` as
declared in [winbridge.h](../libraries/libpe32/include/ciel/winbridge.h).
Use `CIEL_WINAPI` for stdcall exports, plain C for cdecl, and return `NULL`
for unknown symbols. Missing imports fail before the executable starts.

Without a bridge, `winrun` searches beside the executable for a PE32 DLL,
binds its dependencies, calls its process-attach entry point if present and
resolves direct exports by name or ordinal. Forwarders, dependency cycles,
static PE TLS callbacks, SEH, PE32+ and full Windows runtime startup are not
implemented. Use `WINRUN=0` to omit the whole bundle and its bridges from
the image. See [build profiles](live.md#profiles).

The bridge DLLs implement subsets, not complete Windows libraries:

| DLL | Current scope |
|---|---|
| Kernel32, MSVCRT | Single-threaded MinGW CRT startup, console, heap, TLS slots, clocks, handles, files and selected UTF-16 calls. ACP is UTF-8; `C:\` maps to `/`. DLLs remain resident. |
| GDI32 | CPU drawing with pens, brushes, a scalable 8x16 bitmap font, compatible memory DCs and `SRCCOPY` bitmaps. No TrueType or printer DC. |
| User32 | One registered class and one top-level window at a time, static labels, buttons, flat menus, mouse, keyboard and a timer. `MessageBoxA/W` falls back to the console. |
| Advapi32 | ANSI HKCU keys and values only. `winrun.hive` lives in `CIEL_PATH_USER_CONFIG`, shared across programs in that profile. Limit 16 KiB, 4 KiB per value. No system hive or security descriptors. |
| Shell32 | Selected profile folders and opening documents with the Ciel handler. No arbitrary shell command line. |
| WinMM | Synchronous `waveOut` PCM, mono/stereo, unsigned 8-bit or signed 16-bit. No callbacks or mixing API. |
| WS2_32, WSOCK32 | IPv4 TCP and UDP, hostname lookup and address conversion. No asynchronous socket messages. |
| DDraw | DirectDraw v1 windowed XRGB8888 primary and offscreen surfaces, lock/unlock, fills and unscaled copies. No exclusive display, palettes, flip chains or 3D. |
| zlib1 | Only the `crc32` checksum entry point, backed by Ciel's `libdeflate`. |

Numeric resources use the first language in the PE directory. The GUI can
load string blocks, flat standard menus, 32-bit uncompressed alpha icons
and standard dialog templates with button and static controls. No named
resources or DIALOGEX. An import resolving successfully does not guarantee
its full behavior; for example the exception filter is stored, not dispatched.

`make pe32-test` checks the loader on the host. Build the test ISO and run
`python3 tests/qemu/pe32_test.py --iso build/ciel-test.iso --mem 8` to exercise
the generated programs under `/tests`. The normal ISO contains no PE fixtures.

`make -j16 win32-check` separately builds `win32-test.iso` and runs
cross-compiled samples from `tests/win32` at 8 MiB. This optional target
requires `i686-w64-mingw32-gcc`, `i686-w64-mingw32-windres` and Clang.
The C programs use the MinGW startup code. The `msabi` sample uses a Clang
MSVC-targeted object with a custom entry point and MinGW import libraries;
it does not exercise Microsoft's CRT or certify legacy MSVC applications.

To test an unmodified, trusted i386 MinGW build of libpng's repair tool,
pass `WIN_PNG_FIX=/path/to/png-fix-itxt.exe` to `make win32-check`.
Only `win32-test-png.iso` includes that local binary. A generated PNG
contains a short iTXt length, and a second program checks every output byte.

### SDK wrapper

Target **source compatibility**. Use C headers and standard names directly,
not a Linux binary, a Linux syscall personality or renamed Ciel calls.
`make sdk` stages a relocatable `build/sysroot/{usr/include,usr/lib}`.
The driver suppresses host OS headers and Linux defines, sets `__ciel__`,
and retains GCC's intrinsic headers and target libgcc. `-print-sysroot`
prints the selected tree; `CIEL_SYSROOT` can point to a relocated copy.
The kernel interface remains private to the implementation of standard
functions. Existing Ciel extensions and their negative result codes remain
available; standard interfaces use `errno` in the thread control block.

The current subset is **not** a complete ISO C or POSIX implementation:

- Standard streams start unbuffered. `fopen` and `fdopen` default to a
  lazy 1 KiB buffer. `setvbuf` accepts `_IONBF`, `_IOLBF` and `_IOFBF`.
  `fflush(NULL)` drains output, not read-ahead. `fflush(stream)` reconciles
  unread bytes on seekable input. Streams support one-byte pushback,
  64-bit positions, recursive `flockfile`/`ftrylockfile`/`funlockfile`
  and unlocked character I/O. `freopen` takes a path. `tmpfile` requires
  unlinking an open file; prefer it to `tmpnam`.
- Formatted output uses nanoprintf (fixed-point floats, not full scientific
  formatting or `%n`). `sscanf` and `vsscanf` handle integers, strings,
  characters, `%n`, widths and suppression, not floats or scansets.
- `strtof`, `strtod` and `strtold` use the musl scanner with the i586 x87
  backend and the C decimal point. The only locale is C (`POSIX` is an
  alias). `setjmp`/`longjmp` are for non-local exits within a single thread,
  not jumping out of signal handlers.
- Descriptors support relative paths, exclusive creation, append, signed
  64-bit `lseek`, pipes, duplication, directories and symbolic links.
  `fcntl(F_GETFL/F_SETFL)` controls `O_NONBLOCK` on sockets, pipes and
  terminals and `O_APPEND` on writable files. Aliases share these flags.
  `stat`, `lstat` and `fstat` report type, size and mount-local identity.
  FAT identity uses the directory record rather than a mutable first
  cluster; do not persist it across rename or remount. Ownership reflects
  the session, modes describe access, and link counts distinguish unlinked,
  single and multiple (reported as 2). Creation modes do not set Unix
  permissions; `fchmod` and `fchown` reject changes. `rename` does not overwrite.
- `pread`/`pwrite` transfer up to 16 KiB per call without moving the shared
  offset, including on append descriptors. `ftruncate` preserves that offset.
  `fsync` and `fdatasync` synchronize the backing mount, not volatile RAM.
  `F_GETLK`, `F_SETLK` and `F_SETLKW` implement process-owned advisory byte
  ranges, including negative lengths and zero for open-ended ranges. Closing
  **any** descriptor for the object releases that process's locks. The
  system holds up to 256 ranges; blocking waits have no cycle detection.
- `posix_spawn` accepts a null environment (inherit), no attributes or file
  actions. `waitpid` requires an explicit child PID and supports `WNOHANG`.
  Exit status is encoded for `WEXITSTATUS` (including native `128 + signal`
  termination codes, not separate POSIX signal metadata).
  `setenv` and `unsetenv` update the bounded environment inherited by
  children. `system` invokes Ciel's shell with `-c`, not a Unix shell. Monotonic
  timers and `clock` use milliseconds, wall time whole seconds. `gmtime`,
  `localtime`, `mktime` and the supported `strftime` fields use UTC.
- `signal` and `sigaction` cover INT, ABRT, TERM, USR1, USR2 and WINCH;
  KILL cannot be caught or masked. Ctrl+C and PTY resize notify the foreground
  group. `kill` targets yourself or a direct child by positive PID; `raise`
  targets the caller. `sigprocmask` and `pthread_sigmask` change only the
  calling thread's mask, copied at worker creation. `sigpending` reports
  blocked signals. Up to four handlers can nest per thread; deeper delivery
  stays pending. Repeated pending signals coalesce. `SA_NODEFER` suppresses
  implicit self-masking. `SA_SIGINFO` reports the signal, source, sender PID
  and UID (`SI_USER`, `SI_TKILL` or `SI_KERNEL`); the context argument is
  null. `SA_RESETHAND` resets before entry; `SA_RESTART` retries
  channel/socket I/O and child waits, not `poll` or sleep. Return normally;
  no fault recovery or alternate stacks.
- `poll` accepts up to 16 descriptors with input, output, hangup, error
  and invalid-descriptor events. Negative descriptors are ignored.
- Build with `-pthread` for joinable workers, normal mutexes, conditions
  and unnamed, process-private semaphores. Up to seven workers plus the
  initial thread share one PID, heap and file table. Each worker has a
  64 KiB demand-paged stack, low guard page, independent errno and lazy FPU state.
  Join workers to release their slots and stacks. Scheduling is preemptive
  on the boot CPU, not parallel execution on multiple cores.
- Use null attributes. No cancellation or detached workers. Load libraries
  before starting workers; dynamic open/close stays disabled while workers
  run. Initial-exec and global-dynamic `PT_TLS` templates are copied from
  the original ELF at thread creation, not from the creator's mutable data.
  Up to 12 modules share 3968 bytes in the existing TCB page. `dlsym`
  resolves TLS in the calling worker. Serialize environment changes.
  Blocking native audio, DNS and legacy network calls still
  suspend the whole process. Socket and pipe I/O, `poll`, window events, sleeps and child waits
  can suspend one thread while another makes progress.

For an external integration check, obtain the upstream archive from
https://zlib.net/fossils/zlib-1.3.1.tar.gz, build the test ISO and run
`python3 tests/qemu/zlib_port_test.py path/to/zlib-1.3.1.tar.gz`.
The script verifies its digest, compiles unmodified upstream sources and
`test/example.c`, then runs the gzip and compression tests on a temporary
test image. No dependency download is needed for normal builds.

The same harness builds the upstream Lua interpreter and compiler from
https://www.lua.org/ftp/lua-5.4.8.tar.gz. With `build/ciel-test.iso` built,
run `python3 tests/qemu/lua_port_test.py path/to/lua-5.4.8.tar.gz`.
It executes a script, compiles it to `/tmp/script.luac` **in Ciel**, and
executes that bytecode with the same interpreter. The checks include
protected errors, coroutines, table sorting, binary temporary files, math
and UTC dates.

Additional optional tests use upstream sources without patches:

```
python3 tests/qemu/sqlite_port_test.py path/to/sqlite-amalgamation-3500400.zip
python3 tests/qemu/sqlite_port_test.py --journal path/to/sqlite-amalgamation-3500400.zip
python3 tests/qemu/ncurses_port_test.py path/to/ncurses-6.5.tar.gz
python3 tests/qemu/kilo_port_test.py path/to/kilo-323d93b29bd89a2cb446de90c4ed4fea1764176e.tar.gz
python3 tests/qemu/duktape_port_test.py path/to/duktape-2.7.0.tar.xz
```

`python3 tests/qemu/quickjs_port_test.py path/to/quickjs-2025-09-13-2.tar.xz`
builds QuickJS separately, replacing its BSD `tm_gmtoff` expression with
zero only in the temporary copy (Ciel local time is UTC). The engine runs
classes, typed arrays, Unicode regular expressions, BigInt and async jobs
without its Unix shell. The SDK provides `malloc_usable_size`, x87 rounding
mode access and absolute `pthread_cond_timedwait` deadlines. The wall
clock still has one-second precision; relative parking uses millisecond ticks.

SQLite 3.50.4 uses the Unix VFS, in-memory temporary storage and
`SQLITE_THREADSAFE=0` (single-threaded processes). Extension loading is
disabled. A read-only fixture exercises `xFetch` with `PRAGMA mmap_size=65536`.
The WAL test uses a shared writable `-shm` index, holds a reader snapshot
across a second process's commit, tests writer contention and truncates the
WAL at checkpoint. Two more runs interrupt QEMU with the database open:
after syncing an uncommitted WAL tail and after the first synced main-file
write inside a checkpoint. Both must recover only committed rows, pass
`integrity_check`, checkpoint and reopen. This tests specific durable
boundaries, not torn sectors or every possible loss of device caches.
The test creates a new disposable EXT2 image with
e2fsprogs, checks writer contention and rollback, then interrupts the VM
after flushing and syncing uncommitted database pages. After reboot SQLite
must recover the original row, pass `integrity_check` and remove the hot
journal. This tests a synchronized filesystem boundary, **not** arbitrary
power loss: an unclean EXT2 volume still requires separate recovery.
`--journal` instead creates a journaled EXT4 profile and omits the extra
database `xSync` before stopping QEMU. SQLite still syncs its rollback journal.

The ncurses 6.5 narrow build uses the host `tic` compiler, Ciel terminfo
and an isolated test image. It exercises colors, screen updates, scrolling
and input pushback on the console and graphical PTY. Kilo checks raw
input, save and reopen against actual file contents. The Duktape 2.7.0
probe uses the stock JavaScript engine's portable C date provider and
tests closures, exceptions, JSON, dates, regular expressions and GC.
The port tests
use a Pentium with 8 MiB, verify the supplied archive digest and leave
upstream code and binaries out of normal builds. These are integration
probes, not complete upstream test suites.

`<wchar.h>` provides restartable UTF-8 conversion, basic wide string
operations and approximate terminal widths for common combining, CJK
and emoji ranges. Implicit conversion state is per-thread. This does
not provide full Unicode normalization or new fonts.
`getline` and `getdelim` grow caller-owned buffers; free the result even
after encountering EOF.

`make unicode-sdk UCD=/usr/share/unicode/ucd` builds an optional static
`-lunicode` library from one complete local Unicode Character Database
(tested with 17.0.0). `<wctype.h>` exposes category tests,
simple one-scalar case mappings and `ciel_unicode_width`. The width helper
counts wide/full-width printable characters as two cells and nonspacing,
enclosing and format characters as zero; it does not measure whole grapheme
clusters. The base libc and ISO do not link these tables or require UCD.

`<ciel/unicode.h>` adds NFC/NFD normalization and default extended
grapheme segmentation as a separate archive member. Pass arrays of
Unicode scalar values, not UTF-8 bytes. `ciel_grapheme(src, count)`
returns the first cluster length. `ciel_normalize(src, count, NULL, 0,
CIEL_NFC)` measures workspace in scalars; pass a distinct output array
of that capacity for the second call. The returned normalized length
may be smaller. `SIZE_MAX` reports invalid input or insufficient space.
Run `python3 tests/host/unicode_test.py /usr/share/unicode/ucd` for the
UCD normalization and grapheme break vectors. To use the full UCD break
properties for all userland text, build in a separate directory with
`make -j16 BUILD=build/intl GRAPHEMES=1`. The usual build has no UCD
dependency and handles common combining marks, Hangul, emoji modifiers,
ZWJ sequences and flags with compact approximate properties.

### Optional C++ SDK

Run `make -j16 cxx-sdk`, then `sdk/i686-ciel-clang++ -Os demo.cpp -o demo.elf`.
This is an i586 static C++17 subset using Clang i386 SjLj exceptions,
not the host's multilib runtime or a full C++ standard library. The wrapper
uses the Ciel startup arrays and `atexit`. The optional archive provides
ordinary new/delete, local static guards, cleanup, rethrow and typed
catches (exact types and simple public single inheritance). No DWARF
unwinding, general `dynamic_cast`, multiple inheritance matching or
cross-DSO throws. Use `extern "C"` around C headers without linkage guards.
Only C++ programs link the archive. The SDK includes subsets of `<array>`,
`<vector>`, `<string>`, `<utility>` and `<algorithm>`. Strings keep 15 bytes
inline. `sort` uses iterative heapsort. `<map>` and `<set>` share an AVL
tree with bidirectional iteration, lookup, insertion and erasure. `<memory>`
includes move-only `unique_ptr` and `make_unique` for objects and arrays
with default deletion, plus same-type `shared_ptr`, `weak_ptr` and
single-allocation `make_shared` with atomic counts. `<unordered_map>`
has lazily allocated power-of-two buckets, stable node addresses and
cached hashes for rehashing. These are source-level facilities,
not a libstdc++ ABI: no streams, general allocator support or over-aligned
vectors. `lower_bound` and `sort` require random-access iterators.

Run the optional probes and the unmodified TinyXML-2 command-line XML
tester (GitHub tag `10.0.0` archive) separately:

```sh
make -j16 BUILD=build/cxx CXX_PROBE=1 build/cxx/ciel-test.iso
python3 tests/qemu/cxx_test.py build/cxx/ciel-test.iso
make -j16 BUILD=build/optional CXX_PROBE=1 UNICODE_PROBE=1 build/optional/ciel-test.iso
python3 tests/qemu/cxx_test.py build/optional/ciel-test.iso --unicode
make -j16 cxx-sdk build/ciel-test.iso
python3 tests/qemu/tinyxml_port_test.py path/to/tinyxml2-10.0.0.tar.gz
```

Run `make sdk`, then use `sdk/i686-ciel-gcc`. This is a wrapper around
host GCC with i386 multilib and binutils, not a hosted libc or a cross GCC.
The wrapper keeps its historical name but defaults to `-march=i586` with
SSE and SSE2 disabled. Overriding that baseline can make an ELF unusable
on older PCs; the manifest's `architecture=x86` does not check CPU features.
It supplies freestanding flags, the project include/library roots, CRT,
linker script and base archives. `CIEL_BUILD` overrides the absolute build
directory. Use a normal `int main(...)` (not the raw `_start` ABI example).

```sh
sdk/i686-ciel-gcc hello.c -o hello.elf
sdk/i686-ciel-gcc apps/editor/main.c -o editor.elf -lciel -lui -lgfx
sdk/i686-ciel-gcc calc.c -o calc.elf -lmath
sdk/i686-ciel-gcc calc.c -o calc.elf -lm
sdk/i686-ciel-gcc -static hello.c -o hello-static.elf
sdk/i686-ciel-gcc tests/userspace/mathprobe.c -o probe.elf -ldl -lm
readelf -d probe.elf
```

`<math.h>` provides double-precision trigonometry, exponents, logarithms,
rounding, decomposition and roots. `-lm` and `-lmath` use the
same implementation; SDK `INPUT` scripts point to `libmath.so.1` or the
static archive. No symlink is required on the target. `<dlfcn.h>` with
`-ldl` provides `dlopen` (`RTLD_NOW | RTLD_LOCAL`), `dlsym` and `dlclose`
over libciel. A missing dependency rejects launch or returns a null
handle; the serial `[ld]` diagnostic names the failed dependency.

Use `lib` + an ASCII alphanumeric/underscore stem + `.so` optionally
followed by a positive decimal major, without leading zeros. `DT_SONAME`
must match the installed basename. A request for `.so.1` never tries
`.so.2` or `.so`. Unversioned names remain valid for existing fixtures.
Package versions in manifests, SONAME majors, ELF symbol versions
(`ciel_dlvsym`) and provider ABI numbers are independent.

### MIDI and game sounds

`midi_bank_open(&bank, sf2, bytes)` reads the system's General MIDI
SoundFont at `/system/sounds/sky.sf2`. It ships Yingchun Soul's compact
2MGM bank (CC0 1.0 Public Domain, `third_party/2mgm/2MGM.sf2`), providing
all 128 General MIDI Bank 0 melodic programs (with multi-zone key splits
and stereo layers) plus the 47-key Bank 128 percussion kit on MIDI channel
10 (0-based channel 9). `libmidi` implements SF2 2.01 preset/instrument
zone expansion, arbitrary sample rates, one-shot and looped modes, drum
choke groups, exponential volume envelopes, modulation envelopes, Mod LFO,
and a fixed-point 2-pole resonant lowpass filter. The image includes the
notice in `/system/docs/2mgm.txt`.

`midi_open(&player, &bank, smf, bytes, true)` sequences looping Standard
MIDI files (formats 0 and 1, up to 24 PPQN tracks and 48 voices), while
`midi_live(&player, &bank)` and `midi_message(&player, msg)` accept live
MIDI messages. Both opens borrow their input buffers. Keep them and the
bank alive. Tempo events, running status, note on/off, program, volume,
expression, pan, pitch bend (with RPN sensitivity), modulation vibrato,
sustain pedal, reset controllers, all sounds off and all notes off are
supported.
`midi_render(&player, buffer, frames, music, effects)` writes interleaved
signed 16-bit stereo at `MIDI_RATE` (22050 Hz), with two 0-100 gains.
`midi_effect(&player, program, key, velocity, milliseconds)` adds a timed
voice to the same stream. Check `player.error` for malformed events during
streaming. No heap, floating point or kernel audio API is required by the
library. See the arcade player for bounded PCM writes and pause handling.

### Audio: automatic or explicit

Use `-laudio` and `<ciel/media.h>` for a player that discovers formats at
runtime. `ciel_sound_open_file` picks an installed provider by content. An
app that only handles MP3 can instead link `-lmp3` and include
`<mp3.h>`. It needs neither `libaudio` nor a registry lookup.
The SDK link scripts add `libmedia.so.1` for common stream operations and
one provider, not a second copy of the codec.

| Header | SDK option | Accessor | Installed SONAME |
|---|---|---|---|
| `<wav.h>` | `-lwav` | `ciel_wav_decoder()` | `libwav.so.1` |
| `<mp3.h>` | `-lmp3` | `ciel_mp3_decoder()` | `libmp3.so.1` |
| `<vorbis.h>` | `-lvorbis` | `ciel_vorbis_decoder()` | `libvorbis.so.1` |
| `<flac.h>` | `-lflac` | `ciel_flac_decoder()` | `libflac.so.1` |

These are Ciel APIs, not drop-in ABIs for similarly named host libraries.
Relink old direct clients; the previous `libciel`-prefixed audio SONAMEs
are not installed. The common `<ciel/decoder.h>` header still works.
Use the actual SONAME with `ciel_dlopen`. With a borrowed accessor, keep
the library loaded until `ciel_decoder_close`. Direct dependencies are
mandatory at launch. The console-only minimal profile omits the media apps and providers.

```c
#include <ciel/api.h>
#include <mp3.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    int fd = ciel_open(argv[1]);
    if (fd < 0)
        return 2;
    ciel_sound_t sound;
    int status = ciel_decoder_open_file(ciel_mp3_decoder(), fd, &sound);
    if (!status) {
        int16_t pcm[256 * 2];
        if (sound.total != UINT32_MAX)
            status = ciel_decoder_seek(&sound, sound.total / 2);
        if (!status && ciel_decoder_read(&sound, pcm, 256) <= 0)
            status = -1;
        ciel_decoder_close(&sound);
    }
    ciel_close(fd);
    return status ? 3 : 0;
}
```

```sh
make sdk
sdk/i686-ciel-gcc sample.c -o sample.elf -lmp3
readelf -d sample.elf
```

The example decodes a block, not playback. `ciel_decoder_read` returns
stereo PCM16 **frames**, not bytes; short reads are normal. For a callback
reader use `ciel_decoder_open(codec, read, context, &sound)` instead; seek
requires a file. A wrong explicit format fails without trying another
decoder. `ciel_wav_open` and `ciel_wav_read` remain available to old clients.

The runtime providers live in `libraries/codecs/`. Their named accessors
and the loader's `ciel_audio_codec_v1` return the same provider table.
Third-party decoder symbols and memory helpers are private. The older
VFS-based test adapters in `tests/host/legacy_audio/` are not installed.

### Audio metadata

Link `-lmedia` and include `<ciel/media.h>`. `ciel_audio_metadata(fd, &tags,
NULL, NULL)` reads a `ciel_audio_tags_t` without instantiating an audio
decoder. Missing fields are empty, and malformed or unsupported tags may
give partial results. Use a separate open file description: it seeks and
rewinds to zero. Tags are returned as UTF-8, truncated at scalar boundaries.
`<ciel/text.h>` provides bounded UTF-8 conversion and cursor offsets.
Terminal and the boot console decode UTF-8 across read boundaries. The
framebuffer and Terminal have Latin-1 cells; hardware text mode maps to
CP437. The editor, canvas, libui inputs and Terminal use one cell per
cluster, displaying its first glyph or a question mark, not font shaping.
The editor and inputs keep UTF-8 byte offsets and delete whole clusters.
Terminal handles clusters across reads and keeps up to two extended
clipboard entries of 30 bytes per row; overflow copies the displayed glyph.

`font_psf2` accepts uncompressed version-zero 8x16 PSF2 data. Assign
the returned font to `canvas->font` when painting. Keep the source bytes
and caller-owned `glyph_map_t` array alive and unchanged. For a Unicode
table, budget roughly two slots per scalar alias; insufficient space or a
probe chain longer than 32 returns `CIEL_ERR_NO_MEMORY`. Without a table,
glyph indices are scalar values. Multi-scalar sequences are skipped, not
shaped. Missing glyphs fall back to the built-in font and then `?`.

`font_truetype(&font, &face, fd, cache, slots)` borrows a dedicated
seekable descriptor, a `truetype_t` and an array of `glyph_cache_t`.
Keep them alive for the font's lifetime. Glyph pointers are borrowed until
the next lookup. Each slot costs 20 bytes. Unicode cmap formats 4 and 12,
quadratic outlines and translated composites are supported, without hinting.
Outlines larger than 2048 bytes or 256 points per component, excessive
recursion and unsupported transforms fall back to bitmap text.
`font_monospace()` loads the profile's optional `mono.ttf` once per
process with 128 slots. Assign its result to `canvas->font` for fixed cells.

| Container | Metadata | Embedded picture |
|---|---|---|
| MP3 | ID3v2.3/2.4 ordinary text frames; ID3v1 fallback for untagged headers | APIC |
| FLAC | Vorbis comments | Native PICTURE or METADATA_BLOCK_PICTURE |
| Ogg Vorbis | Comment packet, including continuation pages | Base64 METADATA_BLOCK_PICTURE |
| WAV | RIFF LIST/INFO, embedded ID3v2.3/2.4 | APIC in ID3 chunks |

To extract pictures, pass a `ciel_picture_fn` and a context instead of
the two NULLs. The callback borrows a bounded reader for that call only.
Return zero to accept a picture; a front cover can supersede another type.
No linked images are fetched. Encrypted, compressed and unsynchronized ID3
frames are not supported. Indexing reads up to 512 entries per list.

For larger catalogs, zero a `ciel_track_index_t` and call
`ciel_track_append(index, &record, scratch_path)` with a private, unused
path in `CIEL_APP_CACHE`. It returns an immutable record ID or a negative
error. Up to 64 records need no file. Beyond that the index uses a
temporary file discarded on close, retaining a fixed-size cache. Copy
the result of `ciel_track_get(index, id)` before the next operation; NULL
means unavailable. `ciel_track_close` releases the file and resets the
cache. Save a persistent snapshot separately with `ciel_publish_file`.

`ciel_audio_metadata_gain` adds an optional final `int *` for
`REPLAYGAIN_TRACK_GAIN` (Vorbis comments or ID3 TXXX). The result is in
hundredths of a dB, zero if absent. For both track and album values,
`ciel_audio_metadata_replaygain` returns a separate `ciel_replaygain_t`
without growing each track's metadata record. The `present` bits distinguish
zero gain from missing gain. Peaks are millionths of full scale (zero means
unknown). Call `ciel_replaygain_db` in `-laudio` at track or mode changes
to select gain, falling back from album to track and capping it using the
matching peak or, if absent for an album, the track peak. This is a static
gain adjustment, not a limiter for subsequent EQ or untagged audio.
`ciel_audio_equalize` in `-laudio` applies that value plus separate bass,
mid and treble offsets in whole dB to interleaved stereo S16 at 8-48 kHz.
Keep a zero-initialized `ciel_eq_t` per stream; reset it after a seek.
Combined gains saturate at -36 and +18 dB and samples clip to S16.
The flat path leaves samples unchanged. No floating point or SIMD required.

`ciel_image_fit_stream` in `-limage` takes a callback and a destination
of `max_width * max_height` pixels. `ciel_image_fit` accepts a descriptor.
Both fit baseline JPEG tiles and noninterlaced 8-bit RGB/RGBA PNG rows up
to 4096 x 4096 with an 8 MiB input budget. `ciel_image_thumbnail` uses
192 x 192 bounds, the caller's pixel capacity and a 2 MiB input budget.
JPEG uses a 6 KiB workspace, decoder scaling by 1, 2, 4 or 8 and a final
tile resample. PNG uses the streaming zlib filter plus one source scanline,
checking chunk CRCs and the Adler-32 trailer. Only publish pixels after
success. Other formats use installed providers. Fitting a larger provider
image requires temporary ARGB storage (up to 2 MiB for thumbnails, 8 MiB
for fit). BMP reads in row segments, including 24-bit row padding.

For editing, `ciel_image_load(fd, &pixels, &width, &height)` in `-limage`
rewinds a borrowed descriptor and returns zero and a newly allocated
straight-alpha ARGB buffer at native resolution, never a scaled preview.
Release it with `free`. The maximum width and height are each 4096, subject
to provider, process and physical memory limits. `ciel_image_load_limit`
adds a final pixel-count limit and returns `CIEL_ERR_MESSAGE_SIZE` before
allocating an oversized destination. Image Viewer uses it to leave room
for repainting, then falls back to `ciel_image_fit` if needed. This limit
does not include provider scratch storage. Brush uses `ciel_image_load` and
publishes completed encodes with `ciel_publish_file`, checking the previous
revision. Its clipboard entry is a file-copy path pointing to a PNG in
`CIEL_APP_CACHE`; the next copy replaces that file.

For a preview of a file, `ciel_image_preview(fd, pixels, capacity, &w, &h)`
checks a shared cache before decoding. Use a separate readable descriptor;
the offset after a miss is unspecified. `ciel_preview_get` and
`ciel_preview_put` copy ARGB pixels and check the descriptor's original
revision and user ID. These are untrusted hints from applications under
the same account. Image Viewer publishes pixels but always decodes the
original file itself. Explorer and Music Player can reuse folder artwork.

The kernel retains at most four previews (128 KiB combined on compact
systems, otherwise 256 KiB), drops them below 768 KiB free or on logout,
and never pins a file or mount. Mounted files also require the same VFS
generation because on-disk revisions may be reused after node eviction.
Cache admission failure does not turn a successful decode into an error.

### Provider declarations

`libraries/media/providers.txt` lists family, format, MIME, SONAME,
signature offset and hexadecimal bytes. `tools/providers.py` emits sorted,
unique 114-byte v1 records for installed providers only. `ciel_formats`
in `libmedia.so.1` examines up to 32 records per index without opening
ELFs. Decode is the only advertised capability. A bundle's
`lib/libraries.idx` precedes `/system/registry/libraries.idx`. The first
record for a format wins enumeration. At open, candidates are considered
in index order; `ciel_dlopen_from` requires the normal resolver's result
to have the declared origin. Missing or stale records, invalid versions
and rejected signatures are skipped. There is no directory scan fallback.

`ciel_playlist_read(fd, directory, pls, entry, context)` streams paths from
a local playlist of at most 1 MiB. Set `pls` for PLS `FileN=` entries,
otherwise pass zero for M3U or M3U8. The callback receives a borrowed
absolute path and may stop the scan by returning nonzero. The reader
skips comments, URLs and overlong lines. It neither opens the tracks nor
follows nested playlists.

See `libraries/media/include/ciel/media.h`. `ciel_image_codec_v1` and
`ciel_audio_codec_v1` return tables beginning with ABI, size, capabilities
and identification. Only the selected handle supplies the symbol. The
reader returns a count, 0 at EOF or a negative error. Probing replays up
to 64 bytes even for nonseekable readers. Once accepted, a failed decode
is an error, not an attempt to rewind. The caller owns readers and output
buffers. Images use one synchronous decode block, BMP reads a row at a
time. The fallback PNG and JPEG provider uses a callback-driven stb_image
build with a 128 KiB input limit and a 768 KiB scratch arena. WebP allocates
the RIFF container on demand (up to 8 MiB) because simplewebp needs random
access, and releases it and the decoder workspace after use. `ciel_sound_open`
retains its handle until `ciel_sound_close`; keep the stream object at
the same address throughout. Read stereo PCM16 frames incrementally.
Vorbis uses stb pushdata for callbacks and bounded pull reads for files,
one active stream per process, a 64 KiB input window and 384 KiB workspace.
File reads skip large artwork comments without allocating them. MP3 uses scalar minimp3 with an 8 KiB input
window and skips ID3v2 tags. Native FLAC uses dr_flac and a 128 KiB scratch
arena; unusually large blocks may not fit. Both providers stream one track
per process and convert to stereo PCM16. Use `ciel_sound_open_file(fd, &sound)`
for seekable files. `total` and `frames_remaining` count PCM frames, or
`UINT32_MAX` when unknown. `ciel_sound_seek(&sound, fd, frame)` takes an
absolute frame index. WAV uses offsets and FLAC uses the decoder's PCM
seek. MP3 reads Xing/Info counts or scans frame headers, keeping at most
512 offsets and decoding a short lead-in to rebuild the bit reservoir.
Constant-rate Info files first try a byte estimate verified against three
consecutive frames. Other MP3s use the exact index built during scanning
or playback. A first distant jump in a VBR file may still scan headers.
Vorbis switches from pushdata to buffered pull reads on regular files up
to 2 GiB minus one byte, using the last Ogg granule for length and stb's
page seek for positioning. Callback-only streams remain sequential.
Providers are ring-3 code, not sandboxed from their
own caller. See `tests/userspace/mediaprobe.c` for direct and indirect use.
Run `/tests/mediaprobe seek /path/to/track` in the test image to compare
a cold jump near the end with the same 256 frames decoded from the start.

## Test a change

```sh
make -j16
make test
python3 tests/qemu/isolation_image_test.py
python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8
```

Run QEMU scenarios sequentially because they share the QMP port. Use
`make check` for the full suite. New loader or syscall probes belong under
`tests/userspace/` and are listed in `tests/userspace/probes.mk`.

For an optional before/after comparison, keep the matching unstripped
`.elf` beside each `.iso` with the same basename. The benchmark needs
Pillow and `nm`. Run each app separately for cold memory measurements:

```sh
python3 tests/qemu/ui_bench.py --iso build/ciel.iso --mem 8 --app Settings --profile
python3 tests/qemu/ui_bench.py --iso build/ciel.iso --mem 32 --app "Task Manager"
python3 tests/qemu/ui_bench.py --iso build/ciel.iso --mem 32 --drag
python3 tests/qemu/ui_bench.py --iso build/ciel.iso --mem 8 --drag --svga
python3 tests/qemu/ui_bench.py --iso build/ciel.iso --mem 8 --drag --virtio
python3 tests/qemu/ui_bench.py --iso build/ciel.iso --mem 64 --drag --full-hd
python3 tests/qemu/ui_bench.py --iso build/ciel-test.iso --mem 32 --playback
python3 tests/qemu/idle_test.py
python3 tests/qemu/idle_test.py --accel kvm
```

The first run reports the change in physical frames and allocated heap
bytes from idle to open, and the physical delta after closing. These are
system-wide deltas, not additive costs or a process RSS. Reused heap space
can serve new allocations without consuming more frames. Timings are host
wall-clock estimates from QMP input to the first captured matching image
of a stable client region at 800x600, including emulation and capture.
Calculator and Music Player start from Run; timing starts on Enter. Omit
`--app` to exercise all six windows sequentially in one session.

`--profile` samples cumulative counters around each opening (including the
capture interval). ELF mapping, initial dynamic linking and demand page-ins
are separate phases. The IDE ATAPI counter includes reads inside these
phases **and** other optical traffic; do not add it to the phase totals.
Times are approximate millions of guest timestamp-counter ticks, not
milliseconds or instruction counts. Short samples use unsigned 32-bit
deltas; CPUs without TSC report zero timings.

`--drag` instead sends 80 moves per second while holding the Task Manager
title bar. `--virtio` uses the absolute USB tablet and checks hardware cursor
motion and DMA transfer counts separately from CPU framebuffer writes.
Compare the same memory profile: 8 MiB uses a
smaller window than 32 MiB. `--full-hd` instead sets a 1920x1080 monitor
and resizes the client to 1600x900 before starting the motion loop.
Composition and presentation times in the
benchmark are averages per desktop presentation; FPS includes cursor
updates, not physical monitor refreshes.

On Linux with GTK, Xvfb and python-xlib, sample the actual QEMU window
on a private X server instead. These runs use the normal launcher with
a temporary USB disk. Compare the same guest RAM and screen dimensions.
The reported intervals are host observations, not a pass threshold;
Xvfb may use a software renderer even on a host with a GPU.

```sh
VGA=std python3 tests/qemu/drag_display.py
python3 tests/qemu/drag_display.py
VGA=virgl python3 tests/qemu/drag_display.py
```

`--playback` opens the test ISO's sample folder in Music Player and samples
desktop counters for 2.05 seconds starting 650 ms after PCM starts. This skips the first layout
and includes the transition to stopped. Compare changed tiles as well as
submitted tiles; the number of timer callbacks can vary between runs.

Task Manager > Graphics also samples `CIEL_IOCTL_SCANOUT_STATS` for renderer,
cursor plane, DMA volume, GPU copies, queue notifications and timer IRQs.
These are boot counters; the renderer and cursor flag describe the current
mode. Taller windows show the additional rows. The existing
`CIEL_IOCTL_FRAME_STATS` sample is unchanged.
The counters in `ciel_frame_stats_t` are session totals; subtract unsigned
readings across wrap. The tab shows totals for the sample interval except
for FPS. App paint measures elapsed time from begin to commit (including
scheduling); upload counts uncompressed bytes sent by apps, not retained
RAM. Changed tiles exclude identical replacements. `PAT: WC` describes
the firmware framebuffer mapping, not a measured hardware transfer rate.
