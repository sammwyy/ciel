# Using Ciel

[Boot](#boot) | [Desktop](#desktop) | [Library and packages](packages.md) | [Shell](#shell) | [Filesystem](#filesystem) | [Storage](#storage) | [Testing](#testing)

## Boot

Booting the [standard ISO](../README.md#build-and-run) directly uses a RAM
home. On Fedora, install the build and emulation tools with:

```sh
sudo dnf install make gcc libgcc.i686 clang binutils nasm python3 xorriso \
    qemu-system-x86 qemu-img dosfstools mtools e2fsprogs
```

Use `make run` for the classic constrained PC profile (256 MiB RAM, 1 Pentium III
core, 8 MiB VRAM), `make runhigh` for the maxed-out profile (4 GiB RAM, all host
CPU cores with KVM, and `virtio-vga-gl` with 1 GiB VirGL 3D host memory), or
`make run-serial` to also see the boot log in your terminal. Set `MEM=8` for an
8 MiB guest. If the host has no PipeWire backend, use
`make run AUDIODEV=driver=none,id=ciel-audio`.

| Build option | Effect |
|---|---|
| `make run DATA=auto` | Default: disposable 128 MiB EXT2 disk if `mkfs.ext2` is available, otherwise RAM |
| `make run DATA=disk` | Require the disposable disk; keep large downloads in home, not `/tmp` |
| `make run DATA=ram` | Boot the unmodified Live ISO without a writable disk |
| `make run BOOT=fast BOOT_TIMEOUT=0` | Skip the countdown and hide routine startup messages |
| `make run BOOT=verbose BOOT_TIMEOUT=5` | Allow five seconds to choose a mode and show detailed progress |
| `make run PROFILE=test` | Add Kernel self-test to the menu and install diagnostic programs in `/tests` |
| `make run PROFILE=minimal` | Boot the text console without a desktop |
| `make run PROFILE=desktop` | Desktop without games or the browser |
| `make run PROFILE=full` | Complete desktop, including games and the browser |
| `make run WINRUN=0` | Omit Windows program support from the image |

The standard ISO also boots via [x64 UEFI](live.md#uefi-boot). Disable
Secure Boot and select the UEFI CD or USB entry for graphical startup.
The BIOS menu accepts **Up**, **Down** and **Enter**. **Esc** stops
automatic startup. Leave a nonzero `BOOT_TIMEOUT` to have time to press
it. **F2** through **F7** select [firmware display modes](live.md#display-selection).
From the text console, run `desktop` to start graphics. Returning to
the text console requires a reboot.

At **Log in**, the Live ISO selects `sammy`. Enter `1234` and press
**Enter**. This public demo password is not a security boundary. An
installed system lists only its own enabled accounts. Click the username
or press **Up** from the password field to open the list. Select with the
arrow keys and **Enter**. **Tab** cycles through the controls, including
shutdown/restart and the US/ES keyboard selector. The text console uses
the same account verification and does not echo the password.

For remote display on the local machine, use `make runvnc VNC=127.0.0.1:100`
or `make vncweb VNC_WEB_HOST=127.0.0.1` (HTTP port `6080`). Both launchers
bind to all interfaces by default. Plain VNC does not require a password.

## Desktop

The desktop shows the non-hidden entries in `~/desktop` (lowercase).
Double-click or press Enter to open an item. Page Up/Down or the mouse
wheel over empty space switches pages. Right-click an item for the same
file actions as in Files, including Rename, Cut, Copy, Paste, Delete and
Properties. From other folders, use **Create desktop link** on a file,
folder or installed app. To create an item directly on the desktop,
right-click the background and select **New file** or **New folder**.

An arrow marks a symbolic link. Broken links remain visible with a warning.
Files > Properties and `readlink` show the stored target. Moving, copying
or deleting the link does not move, copy or delete its target. Relative
targets start at the link's own directory. For example:

```sh
ln -s ../documents ~/desktop/Documents
readlink ~/desktop/Documents
ls -l ~/desktop
```

RAMFS, EXT2 and compatible EXT4 volumes store real symlinks; FAT volumes can be targets but cannot
store them. Defaults are links created once per profile (tracked by
`~/.config/desktop.seed`). Existing names are not overwritten. Deleting
all icons leaves an empty desktop, including after a new login. A fresh
Live boot starts a new RAM profile.

**Win+I** opens Settings.
Each section opens independently. Opening it again focuses the existing
window; closing Settings leaves the other windows open. Right-click the
desktop for **Terminal**, **Open Desktop folder**, **Display settings** or
**Settings**. Right-click a notification icon and select **Move to hidden
icons**. An arrow appears only when needed. Click it to access hidden
icons, or right-click one there and select **Show on taskbar**. Right-click
empty taskbar space or use **Settings > Taskbar** for all the visibility
switches. System indicators and the default for application icons are saved
per user. Moving a single application icon affects that registration only.

In Terminal, run `settings` by itself or with a section name:
`display`, `appearance`, `defaults`, `sounds`, `mouse`, `keyboard`,
`hardware`, `drives`, `network`, `users`, `datetime`, `about`, `shortcuts`,
`taskbar`, `notices`, or `privacy`.
For example, `settings network` opens just the Network window.

**Settings > Appearance > Theme** changes your desktop colors and light/dark
mode independently. Choose between eight palettes (**Sky**, **Pine**,
**Sunflare**, **Lavanda**, **Rose**, **Dune**, **Scarlet** and **Plate**) in
either Light or Dark mode, adjust UI scale, and pick a background from the
dropdown or galleries (Solid, Gradient, or Picture with fit modes). Apply
updates the taskbar, Start menu, window frames, graphical Terminal, dialogs
and open system-themed applications. Previewing a theme and pressing Esc
leaves your saved choice unchanged. The desktop renders 4-bit antialiased
TrueType fonts via **libfont**, and **Font Manager** lets you inspect, preview,
install (system or per-user) and remove fonts.

The desktop supports multiple **virtual workspaces**, a three-zone configurable
taskbar (pinned apps, icons-only mode and auto-hide), four-edge window resize
with drag-snap, an **Alt+Tab** switcher, desktop icon rubber-band selection and
grid placement, **Trash**, a **Screenshot** tool, a **Lock screen**,
**Notification history** and **Clipboard history**. **File Explorer** supports
multiple tabs, a breadcrumb bar, icon grid view, recursive subfolder search and
dimmed hidden entries; **Terminal** supports multiple tabs, color themes,
reverse search, streamed `~/.shlog` history and `~/.shrc` startup scripts;
**Start > Demos** includes **Hello Triangle**, **Hello Cube**, **Shader Toy**
(4 GPU 3D / CPU fallback modes), **Fractals** and **Nyancat** (with 3D rainbow
mode and chiptune synth); and **Settings > Network** adds a custom CA
certificate store, HTTP/HTTPS proxy settings, configurable DNS servers and DNS
cache controls.

**Background > Browse** opens the file picker in Pictures. Choose a
baseline JPEG or noninterlaced 8-bit RGB/RGBA PNG up to 4096 x 4096
(8 MiB input budget), or a BMP, other PNG,
WebP or progressive JPEG within the installed image codec's normal limits
(up to 320 x 192). Settings saves a reduced copy in `~/.config/wallpaper.bin`
when applied. The desktop fills the workspace, cropping around the center.
Removing the source drive does not remove your background.

**Apply** and **OK** save your theme, background, display mode, keyboard
layout, mouse speed and sound settings in your own `~/.config/desktop.conf`.
The tray and Music Player share the same master volume and mute settings.
The login screen uses the default palette; your settings return after login.
With the standard Live ISO (`make run DATA=ram`), signing out keeps your
choices in RAM, but rebooting clears them. With a persistent EXT2 profile,
the same file survives reboots. The network configuration is separate.

To customize the file directly, use one decimal `key=value` per line
(up to 255 bytes total) and sign in again. Settings manages this file and
rewrites recognized values when saving. `theme` is 0/1/2/3 for Sky/Pine/Sand/Lavanda,
`background` is 0/1/2/3 for Ciel/Midnight/Dusk/Picture, `keyboard` is 0/1 for
US/ES, `mouse` is 1 through 4, `volume` is 0 through 100 and `muted` is
0 or 1. Set `width`, `height` and `depth` together for a display preference.

The **Shell** row in Settings controls desktop shortcuts (visibility and
single-click opening), Quick Launch, clock seconds, longer notices and hover
tips. **Privacy** can stop recording opened documents or hide the list in
Start without deleting it. Use Start > Recent Files to clear earlier entries.
These switches share the per-user `shell` bit mask. Press **1** or **2** to
toggle an option, **Enter** to save, or **Esc** to discard changes.

Open **Settings > Display > Screen** or press **Ctrl+R** in Settings.
The **Current** line shows the active mode. Choose a resolution, then a
color depth where available. **Apply** commits changes and keeps the
dialog open. **OK** applies and closes. **Cancel** discards pending changes
and closes; **Reset** restores the current screen selection without closing.
Use the arrow keys and Enter to choose, Tab to
move between controls, and Esc to close an open list. A read-only value
means the driver has no alternative for that setting. **Automatic** refresh
means the adapter controls the timing. If your saved mode is unavailable
on the current adapter or there is not enough memory, Ciel keeps the boot
mode without overwriting your preference.

On a supported virtual machine, choose **Automatic (fit VM window)** in
**Resolution** to follow the host window. This is the default when the
guest can receive size requests and you have not saved a fixed mode.
Enable **View > Auto-resize Guest Display** in VirtualBox or **Autofit
Guest** in VMware. A fixed resolution stops following the host until you
choose Automatic again. Look for **(16:9)** next to widescreen modes.
The list depends on the adapter, available RAM and VRAM. Ciel will not
shrink below 640x480.

| Key | Action |
|-----|--------|
| `Win` (tap), `Ctrl+Esc` or `F12` | open / close the start menu |
| `Up` `Down` | move through the focused categories or apps |
| `Enter` | expand / collapse a category, launch the selected app |
| `Right` / `Left` | focus the category's apps / return to the categories |
| `Esc` | close the start menu or a context menu |
| `Alt+Tab` | switch to the next window |
| `Alt+F4` | close the focused window |
| `Ctrl+Shift+Esc` | Task Manager |
| `Win+D`, `Ctrl+Alt+D` | show the desktop / restore the windows |
| `Win+E`, `Ctrl+Alt+F` | Files |
| `Win+T`, `Ctrl+Alt+T` | Terminal |
| `Win+I` | Settings |
| `Win+F` | Find applications, folders and documents |
| `Win+R` | Run an application, path or shell command |
| `Win+Left` / `Win+Right` | tile the focused window into a screen half |
| `Win+Up` / `Win+Down` | maximise / restore or minimise |

Double-click a title bar to maximize a window. Drag the lower-right
corner to resize it. Click a taskbar indicator to open its panel. Click it
again, click elsewhere or press **Esc** to dismiss it.
When space is tight, task buttons show only icons. Use the arrows or
scroll the wheel over the buttons to reach windows that do not fit.

- **Network** shows the current address. Use **Network settings** for DHCP. With
  the experimental Wi-Fi adapter, pick a network, check its security mode
  and confirm the connection. **Refresh** repeats the scan while disconnected.
- **Volume** has a slider and a mute switch. The wheel adjusts the level
  even with the panel closed. **EN/ES** changes the keyboard layout.
- **Removable drives** opens mounted USB and SD volumes or unmounts them.
  Close open files first and unmount every volume before unplugging a drive.
- The memory gauge shows free RAM and opens Task Manager. The clock opens
  the calendar with a link to Date & Time.
- Music Player adds an icon while running. Click to bring the player back
  or right-click it and select **Play / Pause**.

**Start** opens your home when you select your username. **Recent Files**
lists up to ten documents launched by this account; use **Clear History**
to forget them. Categories come directly from application manifests.
They move under **Applications** only when the menu would exceed the
workspace. **Settings** opens the full panel. **Run** opens the command dialog.

**Find** searches installed applications, your non-hidden personal files,
shared folders, system docs and mounted volumes in batches. Refine the
query if it reaches 32 matches. In **Run**, use the arrows and **Tab**
to complete a suggestion, then **Enter** to open it. Commands run in
Terminal. Run keeps eight entries per account; prefix a command with
a space to omit it from this history.

**Log Out** returns to the login screen without rebooting. Save your work
first: confirming closes all processes, including background jobs. A RAM
home is lost at shutdown; the disposable disk is lost when QEMU exits.
On installed profiles, `/tmp` and
`/run` are cleared between sessions; use `/shared` to exchange files.

### Task Manager

Use **Ctrl+Shift+Esc** to open Task Manager. Click column headings to sort
entries, or select a row and press Enter for its properties and memory
breakdown. **End Process** or Delete asks for confirmation; Enter or Esc
cancels.

Switch between **Applications**, **Processes** (grouped nested process tree),
**Performance** (overall and per-core CPU utilization graphs plus SMP AP
dispatch counters), **Memory** (exact physical memory color map, category
breakdown cards and top processes via `CIEL_IOCTL_MEMORY_MAP`), **I/O**,
**Graphics** (VRAM usage, `presents/s`, `MiB/s`, real-time **GPU engine %** and
**3D %**, active 3D backend such as `VirGL 3D`, `SVGA3D` or `Software (CPU)`,
and `draws/s` / `tri/s` throughput) and **Devices** (PCI functions and bound
drivers). The graphs show up to 60 samples; F5 refreshes even while paused.

In Settings and Task Manager, hover over a menu title to highlight it.
Click to open, then move across titles to switch menus. F10 opens the
menu bar from the keyboard; use arrows, Enter and Esc to navigate.

### Files and documents

Files opens in your home directory and updates the current folder when
another application changes it. If the folder moves or disappears, Files
returns to an available parent. Press **Ctrl+H** to show hidden entries,
**F2** to rename a file and **F5** to refresh manually. Use the arrow
keys, mouse wheel or Page Up/Down to move between pages of 64 entries.
A `+` after the page number means more entries are available. Each page
starts with folders, then files. Click a column to sort the current page;
click again to reverse it.

**Places** shows Home, personal folders, the system root and available
volumes. **Tree** shows the current path and its child folders. Use the
wheel over the sidebar to reach off-screen entries. The address arrow
opens recent locations. Use **Ctrl+L** to edit the address (**Ctrl+A**
selects it) or **Ctrl+F** to filter the folder by name, then press Enter.
Esc clears an applied filter. The list button switches between names and
details. Use **Tools > Default apps** to manage file associations.

Single-click selects; double-click or Enter opens a file with its associated
app. Text goes to the editor. Right-click an item for **Properties**, rename,
delete, clipboard actions and **Open with**. Right-click empty space to paste
or create a file or folder. Ctrl+click toggles a selection, Shift extends it,
and Ctrl+A selects the current page. Rename and delete take one item at a time.
Ctrl+C/X/V copy, cut and paste the selection. A duplicate copy gets a new
name before its extension; a move never overwrites. The clipboard holds up to
2048 bytes of paths or text. In text fields, drag or use Shift+arrows to select.

The Places corner shows an audio file's name, format and, when recognized,
sample rate and channels, without playing it.
Files and Image Viewer can fit large baseline JPEG and noninterlaced
8-bit RGB/RGBA PNG images during decoding. BMP and WebP previews need
enough memory for the full-size picture. Unsupported images retain their file
icon. **Modified** shows the recorded date or `-` if unavailable. ISO
builds use a fixed recording date for reproducibility.

Press **Ctrl+O** to choose an application for a document. Select
**Open once** or **Always use**. **Other apps** lists graphical apps for a
one-time launch without checking format support. To change a saved choice, open
**Settings > Defaults**. See [document associations](programs.md#documents-and-defaults).

Text Editor starts with an unnamed document when launched without a path.
**Ctrl+N**, **Ctrl+T** or **+** creates another tab. Use **Ctrl+Tab** or
**Ctrl+Shift+Tab** to cycle and **Ctrl+Shift+W** or the small **X** next
to the tabs to close one. Up to four tabs share the 256 KiB text arena,
each with its own undo history, cursor, wrap setting and file watch.
**Ctrl+O** opens the system file window and uses another tab if needed.
**Ctrl+S** asks for a destination on the first save, then updates
that document. An explicit `edit file.txt` already supplies a destination.
**Ctrl+Shift+S** always opens **Save as**. **Ctrl+L** jumps to a line.
**Ctrl+H** opens Replace: Tab switches fields, Enter replaces one match,
Shift+Enter replaces all non-overlapping matches. Each change uses the
bounded undo history. Enter in the document follows its first LF or CRLF
line ending. **Ctrl+F** opens Find; use
Enter or Shift+Enter to search forward or backward, Esc to return to
the match and Ctrl+G to repeat. Search is literal, case sensitive and wraps
within the loaded text. **View > Wrap lines** or **Ctrl+W** wraps long
lines at character boundaries without inserting newlines. Up/Down follow
visual rows; Home, End, line numbers and Ctrl+L still use file lines.
Toggle line numbers and C syntax colors in View. The editor enables
highlighting by default for `.c` and `.h` files. For an optional document
font, put a TrueType font in `~/.config/mono.ttf` and reopen the editor.
Characters still occupy 8x16 cells. Missing or unsupported glyphs use
the built-in bitmap. If another program changes
the file, the editor keeps your edits and suggests an unused `copy.txt`
or numbered copy in Documents. **Ctrl+R** confirms replacement of the
selected version only. **Esc** cancels. When reopening the current file or
closing with unsaved edits, **Ctrl+D** discards the displayed tab's edits;
**Esc** keeps them. Alt+F4 asks separately for each modified tab.

Three seconds after an edit, Text Editor snapshots the unsaved bytes in
its per-user app data, separately from the original. After an unexpected
exit, launch `edit` **without a filename** to recover up to four inactive
drafts as modified, unnamed tabs. Ctrl+S asks where to save each. Saving or
explicitly discarding an edit clears its draft. Live RAM drafts do not
survive a reboot; persistent profiles store the text unencrypted. Recovery
has eight slots and needs 16 bytes of spare document capacity plus space
for the snapshot. Save manually if the editor reports a recovery error.

Files larger than 256 KiB, or too large for available memory, open
read-only. Page Up/Down moves through 4 KiB sections.

### Games

Every entry in **Start > Games** opens a separate application. In the three
arcade games, **Enter** starts or pauses play,
**F2** restarts, **M** toggles sound and **Esc** pauses or exits. Switching
windows pauses play. **Options > Volume** adjusts music and effects
separately without changing the system volume. **F10** opens the menu.
Each game saves its best score and levels for music and effects per user.
If the audio device is busy, pause and resume to try again.

- **Snake** (`snake`): turn with the arrow keys or WASD. Eat apples to grow
  and speed up. Avoid the walls and your own tail. Music: *The Orchard*.
- **Brickwave** (`brickwave`): select Easy, Normal or Hard with the arrows
  and Enter. Move with the mouse or left/right (A/D). Click or press Space
  to serve. Aim with the paddle edges. Catch **W** for a wider paddle,
  **S** to slow the ball, **+** for a life or **B** for a one-hit barrier.
  Clear eight stages. Each of two continues restores three lives and
  restarts the current stage at its entry score. Losing the last ball with
  no continues left ends the run. Reopen and select **Resume** to serve
  again with your saved bricks, score, lives, continues and difficulty.
  The game saves on stage changes, lost balls and exit. A new game replaces
  the checkpoint. Live RAM-only profiles lose saves at shutdown. Music:
  Tchaikovsky's *Dance of the Sugar Plum Fairy*.
- **Snowfall** (`snowfall`): move with left/right, rotate clockwise with
  Up or X and counterclockwise with Z. Each new piece ignores directions
  held over from the last one. You can move or rotate immediately before
  gravity starts. Hold Down for one point per step and a quick lock on
  landing; release it before landing for more time to adjust. Tap Down
  on a grounded piece to lock it immediately, or press Space for an
  instant drop worth two points per step. Only complete
  rows disappear. Clearing one to four rows scores 100, 300, 600 or 1000
  points. Each successive clearing piece adds another 60 to the streak
  bonus. Rotate into a pocket blocked on both sides and above for an
  **Ice twist** worth 150 plus 150 per row. These bonuses and row points
  scale with level. Every six rows change the palette and raise the level;
  gravity reaches one step every 50 ms at level 16. Music: *Night Train*,
  an arrangement of the traditional Russian song *Korobeiniki*.

The following board, puzzle and card games open directly on the board.
**F2** starts a new game, **R** restarts the same deal or room, and **U**
undoes up to 32 moves except in Minefield. **Help > How to play** shows
the rules for the current game. **Options > Sound** (M) and
**Options > Animations** toggle short MIDI effects and motion separately.
New moves take effect immediately, even during an animation. Games release
the audio device when the last effect finishes.

- **Minefield** (`minefield`): uncover safe squares with the left button,
  flag suspected mines with the right. Click a number with enough adjacent
  flags to uncover its other neighbors. Choose 10, 40 or 99 mines in Options.
- **Boxshift** (`boxshift`): use the arrows or WASD to push the crates
  onto the docks. Enter advances after a win. Page Up/Down changes rooms.
- **Mahjong** (`mahjong`): remove pairs from 144 tiles. A tile must have
  a free side and nothing above it. **H** hints and **S** shuffles.
- **Klondike** (`klondike`): draw one card at a time. Stack down in
  alternating colors and build the four foundations up by suit from Ace.
- **Spider** (`spider`): choose one, two or four suits in Options. Complete
  eight King-to-Ace runs. Fill all columns before dealing the next row.
- **FreeCell** (`freecell`): use the four cells to rearrange the eight
  columns. In FreeCell and Klondike, right-click to send a card home.
- **Chess** (`chess`): two players take turns on the same computer.
  Click a piece to see legal moves. Move the king two squares to castle;
  choose a promotion piece beside the board. There is no computer player.

### Web Browser

Open **Start > Internet > Web Browser** or run `surftable` in a graphical
Terminal. The window title is **Surftable**. Its start page and guide
work offline. Files opens `.html` and `.htm` documents in Surftable by
default. You can also pass a path or a URL:

```sh
surftable https://example.com/
surftable /users/sammy/documents/index.html
```

**Ctrl+T** or **+** opens a new tab. **Ctrl+W** or its **x** closes it.
Switch with **Ctrl+Tab** or **Ctrl+Shift+Tab**. **Ctrl+click** opens a
link in a new tab. Up to four tabs keep their own page, form values,
scroll position and 16 history entries. Closing the last tab exits.

Press **Ctrl+L** to edit the address and **Enter** to go. A bare host
uses HTTPS. An explicit port other than 443 selects HTTP unless you
include the scheme. For example, `10.0.2.2:8080` reaches an HTTP server
on the QEMU host. Use **Ctrl+O** for a local file, **Ctrl+Left/Right**
for history and **F5** to reload. The wheel, arrows, Page Up/Down and
Home/End scroll the page. **Esc** or **Stop** cancels a transfer. On
connection failure retry, edit the address or go back to the previous
page without reloading it. The current page stays visible during a load;
an animated tab indicator marks the transfer. The browser never automatically
resends POST or falls back from HTTPS to HTTP on certificate errors.

Right-click a link to open it in another tab or window, copy its text or
address, or save the target. **Ctrl+S** saves the current page source,
not a complete offline copy. Attachments and non-document MIME types
open **Save as** after transfer, without replacing the current document.
Right-click pictures or media to copy their URL, save to Downloads or
pick a destination. Files are never overwritten. Leave enough space
for both the staged transfer and the final copy.

Use **Play** or focus a player with **Tab** and press **Enter** or
**Space**. Media loads only on request, from the same origin, before
playback. Click the timeline to seek when the codec supports it.
One player per window can play WAV, MP3, Ogg Vorbis or FLAC, or the
first MJPEG video stream of a simple AVI without its audio track.
AVI playback uses one decoded frame (at most 320 x 192), indexes at
most 8192 frames and does not support MP4, H.264 or WebM.

**Ctrl+K** focuses a text input. Use **Tab** or **Shift+Tab** to move
between links and controls, **Space** for checkboxes, arrows for select
lists and **Enter** to submit. The start page sends searches to DuckDuckGo
Lite only when submitted. The browser supports URL-encoded GET and POST,
not file uploads, cookies or JavaScript. Password fields require HTTPS
POST. Some sites, including Google Search, may show a JavaScript
requirement instead of results.

Surftable displays HTML and plain text with a proportional font, lists,
links, images, forms, nested tables, width-based media queries, basic
Flexbox and Grid. The bundled typeface includes hiragana and katakana
but not a full set of kanji. Left/Right
pan wide layouts. It isn't a full CSS engine.
Transfers run in child processes. The main document no longer has a fixed
128 KiB cutoff: a temporary file backs the source, and layout retains a
window around the viewport. Very long pages can take longer to reflow.
Available storage, RAM and mapping space still apply, especially on a
RAM-only profile. Up to six stylesheets (256 KiB each) and 32 unique
images (1 MiB each, 1.5 MiB total decoded image budget per page) load
automatically from the same origin without redirects. On HTTPS pages,
right-click a placeholder and choose **Load external image** to request
one HTTPS picture from another host. This contacts that host directly
and applies only to this page. Indexed GIFs
support a single non-interlaced, full-size first frame. A network
document cannot load local files.

### Document Viewer

Open **Start > Accessories > Document Viewer** or run `docview` to start
with no document. Open a PDF, DOCX or ODT in Files, drop it on
the viewer, or run `docview report.pdf`. The viewer never edits the file.

- **Ctrl+O** opens a document. **F5** rereads the file. A failed
  open keeps the last readable page.
- **Page Up** and **Page Down** change pages. **Home** and **End** jump
  to the first and last pages. Scroll with the wheel or drag the paper.
- **0** fits the width, **1** restores 100%, and **+** and **-** zoom.
- **Ctrl+F** searches text runs on this page. Press **Enter** for the
  next match and **Esc** to dismiss the search. **Ctrl+C** copies the
  page text if it fits the system clipboard.

PDF preserves page positions with substitute fonts. Complex paths,
forms, rotated text, some image encodings and font mappings may be
missing or approximate. Encrypted PDFs are not supported. DOCX and ODT
use a reading layout with headings, emphasis, lists, explicit page
breaks and small embedded PNG/JPEG pictures. Pagination can differ from
Word or Writer. Tables become tab-separated text. No macros, scripts or
external resources run. Legacy binary `.doc` files need conversion first.

### Brush

Open **Start > Accessories > Brush**, run `brush [picture]` or choose
**Open with > Brush** in Files. Image Viewer remains the default viewer.
**Ctrl+N** creates a white or transparent canvas. **Ctrl+O** opens a PNG,
WebP, BMP or JPEG at its original resolution (up to 4096 pixels per side,
subject to memory and decoder limits). The wheel zooms; the hand pans.
Use **0** to fit, **1** for actual size and **G** for a pixel grid at 4x or higher.

- Draw with the pencil, brush, spray, bucket, eraser, text or shapes.
  **[** and **]** change the tool size. Click the tip name to switch
  between round, square and slanted strokes. **Fill** fills closed shapes.
- Left and right buttons use the primary and secondary colors. Click either
  overlapping square to swap. **Edit...** opens the color mixer. Use the
  sliders or type `#RRGGBB` or `#RRGGBBAA` (alpha last). Alpha
  controls opacity; zero alpha, the checkerboard swatch or **T** erases.
  The checkerboard is a preview, not part of the saved picture.
- Click **Classic** to cycle through Classic, Sunset and Lagoon. Click a
  **+** to keep the current color, including opacity, in one of twelve
  personal slots. Right-click a slot to replace it. Custom colors are saved
  in your profile, not in the picture.
- Drag a rectangle with Select. Drag inside to move it, use **Ctrl+X/C/V**
  to cut, copy or paste, or choose **Image > Crop to selection**. Paste
  accepts an image copied in Files. You can also drag in a file or choose
  **Edit > Paste from**. Drag the floating image, then press **Enter** to
  apply or **Esc** to cancel. Content outside the canvas is clipped.
- **Ctrl+Z** undoes and **Ctrl+Y** redoes. History is kept in memory and
  older edits expire as the history fills. **Ctrl+S** saves the current file.
  **Ctrl+Shift+S** saves a new copy and switches to it. Enter a `.png` or
  `.webp` name for lossless transparency (up to 8 MiB encoded).
  BMP exports use a white background;
  JPEG is import-only. Save defaults to PNG for new pictures and JPEG imports.

### Image Viewer

Run `view` to start with no image or `view picture.png` to open a file.
Open a BMP, PNG, JPEG or WebP with **Ctrl+O** or drop it from Files.
**Left** and **Right** browse pictures in the same folder by name, wrapping
at either end. **F5** reloads the file. A failed switch keeps the current picture.

- Use the wheel to zoom around the pointer, or **+** and **-** around the
  center. Drag to pan. **0** fits the window and **1** shows one decoded
  pixel per screen pixel. When memory is tight, the status bar labels a
  reduced **Preview** and shows its dimensions instead of the original's.
- **View > Transparency grid** switches between a checkerboard and white.
- **Ctrl+C** copies the original file for pasting in Files or Brush.
  **Ctrl+E** opens that file in Brush, even when viewing a reduced preview.

### Audio

**Music Player** plays PCM16 WAV, Ogg Vorbis, MP3 and
native FLAC (mono or stereo, 8-48 kHz, subject to decoder memory limits).

- `play` opens the library. If the last track is still available after a
  normal exit, the player resumes it, restoring the paused state and frame
  position when rate and duration still match. Otherwise it stays idle.
  An explicit path takes precedence.
  As with favorites, persistence across boots requires a persistent profile.
  `play music` opens a folder. Opening a file in Files or running
  `play music/song.wav` starts in mini mode with its neighboring tracks.
- **Ctrl+M** or the lower-right button switches layouts without restarting
  playback. **Space** pauses or resumes, **R** restarts and **[** / **]**
  change tracks. For WAV, MP3, Ogg Vorbis and FLAC with a known duration, click or drag
  the timeline, or use Left/Right to seek five seconds. The negative time
  is time remaining. MP3 files without Xing/Info counts may take longer
  to open. Constant-rate MP3s with an Info header can jump directly to
  distant positions. **EQ** boosts bass by 3 dB when flat, or resets all
  bands. In **Tools**, click Bass, Mid or Treble to cycle that band through
  0, +3, +6, -6 and -3 dB. **ReplayGain** cycles through Off, Track
  and Album. Album uses the same gain across a tagged album and falls back
  to Track if there is no album gain. The player caps the gain using a
  declared peak when available. Manual EQ boosts can still clip. These
  controls start off, affect newly queued audio and leave master volume alone.
- In the library, select with a click, play with Enter or a double click,
  search with **Ctrl+F** and add tracks with **+ Add**. **Ctrl+O** opens
  a separate selection window in either layout while playback continues.
  Double-click folders to navigate. Check files with the mouse or Space,
  then press **Open**. **Use folder** or Ctrl+Enter imports the current
  directory. Esc cancels without stopping the current track. Artists,
  Albums and Genres order the list by tag. Use Edit or **Ctrl+D** to toggle
  a favorite. The player stores favorite paths in its own `favorites.m3u8`
  (up to 64 KiB) and loads them when launched without a file. Remove never
  deletes the underlying track.
- Open M3U, M3U8 and PLS files with local paths in file order. The player
  queues additional distinct tracks and ignores URLs and nested playlists.
- **Ctrl+S** or **File > Save library** saves the current track list,
  folders and tags. A save requested during a scan waits for it to finish.
  `play` without arguments restores that index; adding or removing tracks
  in this mode also saves the library on exit. Opening an explicit path
  starts a separate list: only Ctrl+S replaces the saved library.
- The library holds up to 4096 tracks across 12 folders. Only 64 metadata
  records stay in the cache; the rest need writable profile space. A
  diskless profile uses RAM for its files. To refresh a saved snapshot,
  reopen the folder and save it again. Scanning continues during playback without descending
  into subfolders. **Ctrl+I**, Tools > Track info or a click on the mini
  cover shows the current title, artist, album, genre, date, track, length,
  sample rate and artwork. Multiple file picks queue in selection order.
  Embedded artwork takes precedence over `cover.jpg`, `cover.png`,
  `cover.bmp` or `cover.webp` in the track folder. A missing title falls
  back to the filename. Unsupported art never prevents playback.
  See [tag and image limits](programs.md#audio-metadata).

## Shell

Each shell has its own working directory, history, aliases and environment.
Up/Down recall commands, Tab completes local names and Ctrl+L clears the
screen. `exit` or Ctrl+D at an empty prompt closes Terminal and ends its
jobs. In the text console, exiting starts a fresh shell.

In Terminal, drag to select text, press Ctrl+Shift+C to copy and Ctrl+V
to paste. Page Up/Down and the mouse wheel scroll through recent output.

### Commands

`help` groups commands by task. `help syntax` explains shell operators;
`help grep` and `grep --help` show usage and options. `corebox --help` lists
the local tools in `/system/bin/corebox.elf`. `ls /` and `corebox ls /`
run the same code. Network commands use `/system/bin/netutils.elf`.
The shell owns `cd`, `exit`, `history`, `source`, `export`, `unset`,
`alias`, job control, lookup, document launch and authorized system actions.
Built-ins cannot be pipeline stages or background jobs. To isolate a
session change use `shell -c 'cd /tmp; pwd'`.

```sh
cd ~/documents
echo "Draft" > notes.txt
grep -n Draft notes.txt | head -n 5
open notes.txt
```

`open` launches a graphical application. In the text console use `cat`
to read the file or start the desktop first.

| Task | Commands |
|---|---|
| Navigate | `pwd`, `cd`, `ls -lah`, `tree` |
| Manage files | `mkdir -p`, `touch`, `cp -r`, `mv`, `rm`, `stat` |
| Process text | `cat`, `grep`, `head`, `tail`, `sort`, `wc` |
| Check the system | `uname -a`, `sysinfo`, `free`, `date`, `uptime` |
| Check the network | `ifconfig`, `dhcp`, `ping`, `nslookup` |
| Transfer HTTP or HTTPS data | `curl`, `wget` |
| Manage volumes | `diskman list`, `diskman shell`, `mount`, `sync`, `unmount` |
| End the session | `shutdown`, `reboot` |

### Network tools

Run `netutils --help` to list the tools, or call them directly:

```sh
ifconfig -a
dhcp eth0
ping -c 3 10.0.2.2
nslookup example.com
curl -I http://example.com/
curl -r 0-1023 -o /tmp/header http://10.0.2.2:8000/archive.bin
curl -fsSL https://example.com/ | head -n5
wget -O ~/downloads/song.wav http://10.0.2.2:8000/song.wav
```

Replace the example address with your server. `curl` writes the body to
stdout, `curl -i URL` also prints headers, and `wget` defaults to a
new file. Use `wget -qO- URL` to pipe the body instead. `curl -o FILE` and
`wget -O FILE` refuse to replace existing files. Downloads stream to a
temporary file beside the destination. The kernel writes dirty pages to
disk as needed; the tools sync before publishing and again after renaming.
Interrupting a download discards the partial
file. `wget` prints progress unless quiet. For downloads larger than RAM,
use `make run DATA=disk` or a [persistent profile](#storage) and save under
`~/downloads`. `/tmp` always uses RAM.

`curl -r FIRST-LAST` (or `--range`) requests one inclusive byte interval.
`curl --compressed` and `wget --compressed` request gzip and verify up to
64 MiB of expanded data. Do not combine this with a byte range. Ordinary
downloads can resume a broken connection twice if the server supplies
a strong ETag and honors If-Range. This does not append to existing files.
Both 32-bit offsets are required. The server must return exactly that
interval with status 206, Content-Range and Content-Length. A full response
is not a substitute. This does not append to an existing partial file.

Requests use `curl/<version> (Ciel)` or `wget/<version> (Ciel)` with
Ciel's version, including on redirects.
Separate commands can keep up to eight transfers open system-wide.
HTTP and HTTPS try IPv4 first, then IPv6 if the connection fails.
Without an IPv4 DNS server, Ciel can use a recursive server announced
by an IPv6 router. Plain HTTP accepts bracketed IPv6 addresses such as
`http://[fd00::2]:8080/`. HTTPS negotiates TLS 1.3 or TLS 1.2 with the bundled
Mozilla roots. It verifies a DNS hostname, certificate chain and validity
dates. Use a UTC hardware clock and RDSEED, RDRAND, a FIFO or CRB TPM 2.0 or a trusted
VirtIO entropy device (`-device virtio-rng-pci,disable-modern=on` in QEMU,
included in `make run`).
Numeric HTTPS URLs and redirects from HTTPS to HTTP are not supported.
The minimal image uses BearSSL and TLS 1.2 only. Plain HTTP remains
available without hardware entropy.

For a private server, supply one trusted PEM CA with `curl --cacert FILE`
or `wget --ca-certificate FILE`. Obtain that file through a trusted channel.
To route HTTPS to a specific IPv4 or IPv6 address without disabling name checks:

```sh
curl --cacert ~/ca.pem --resolve files.test:443:10.0.2.2 https://files.test/
curl --cacert ~/ca.pem --resolve files.test:443:[fd00::2] https://files.test/
```

Foreground commands wait for completion. Press Ctrl+C to cancel or append
`&` to use the prompt while a command runs. `dhcp` keeps the previous
configuration if renewal fails.

### Operators

Stages run concurrently. Each pipe uses a 4 KiB ring regardless of input
size. The shell waits for all stages and reports the last stage's exit
status. Errors use descriptor 2, separate from the pipe.

| Syntax | Meaning |
|--------|---------|
| `cmd > file` | write the output to a file (created or truncated) |
| `cmd >> file` | append |
| `cmd < file` | read the input from a file |
| `cmd 2> file`, `cmd 2>> file` | redirect or append errors |
| `a \| b` | pipe a's output into b |
| `a & b`, `a ; b` | start a in the background, or wait for a before starting b |
| `a && b` | run b only if a succeeded |
| `a \|\| b` | run b only if a failed |

Words honour `'single'` and `"double"` quotes and `\` escapes, and a leading
`~` expands to the current user's directory (`/users/sammy` on Live).
`whoami`, `id` and `users` show the login name, current identity and
account list. `$USER`, `$HOME`, `$DISPLAY_NAME`, `$UID`, `$GROUP` and
`$GID` are initialized by Ciel. Changing these variables does not change
identity, permissions or the meaning of `~`. `$NAME`, `${NAME}` and `$?`
expand outside single quotes without reparsing or word splitting. An
unquoted `#` at the start of a word starts a comment. `alias show=echo` defines
a single-word alias; `alias show=` removes it. `source FILE` runs one
line at a time in this shell; nested source is not supported. `shell -c`
does not print a prompt or accept background jobs.

Use `jobs` for group IDs, Ctrl+Z to suspend, `bg [id]` and `fg [id]`
to resume. Background terminal reads wait for foreground ownership.
`kill PID` targets a process in this session. Children are collected
automatically; `reap PID` handles an exited orphan.

### Limits

Process and window counts depend on available memory, not a fixed number
of slots. Terminal and its shell are separate processes.
The interactive line limit is 511 bytes. External commands accept 16
arguments including the name, fitting in the initial stack page. `cat`,
`head` and `wc` stream input; `grep` accepts text lines up to 4096 bytes
and patterns up to 192 bytes. `tail` retains at most 16 KiB and `sort`
accepts up to 1024 lines in 16 KiB. Exceeding these limits reports an
error, not a truncated result. This is not a POSIX scripting language.

## Filesystem

The standard ISO uses a volatile RAM profile. An [explicit data image](#storage)
persists `/users`, `/config`, `/data` and managed additions to `/apps` without
changing application paths. `/run` and `/tmp` stay in RAM. `/shared`
persists on an authenticated profile and is visible to all its accounts.

| Location | Purpose |
|---|---|
| `/system` | Protected OS: `bin` utilities, `lib` official shared libraries, `docs` embedded help |
| `/apps` | Managed global `.app` directories, read-only after boot |
| `/config`, `/data` | Global settings and mutable state, including `apps/<id>` on demand |
| `/users/<name>` | Home (`~`) of the signed-in user: desktop, documents, downloads, pictures, music and videos |
| `~/.apps`, `~/.bin` | Personal bundles and independent command executables |
| `~/.config`, `~/.data`, `~/.cache` | Personal settings, data and regenerable cache, each with `apps/<id>` on demand |
| `/shared` | Shared files |
| `/volumes` | External filesystems, read-only by default; device names are not mount names |
| `/run`, `/tmp` | Runtime state and scratch files respectively |

### Applications and commands

A bundle is a directory such as `/apps/editor.app/` with a text `manifest`
and `main.elf`. The permanent ID (`org.ciel.editor`) is independent of both
the physical folder and the visible name. Only add `bin/`, `lib/`,
`assets/` or `locales/` when used. Files shows an installed bundle as one
entry with its manifest icon and name. Double-click launches its graphical
entry; Ctrl+Enter opens the folder. Ctrl+H toggles hidden files.

Global bundles come from the OS image. To install a personal bundle,
copy it into `~/.apps` and run `refresh`. Do the same after removal or
changes. Personal software cannot claim an official `org.ciel.*` identity
or override an installed global ID.

The shell checks built-ins first. Use a slash for an explicit path
(`./tool`, `../program.elf` or `/volumes/Storage/tool.elf`). Bare external
names search protected `/system/bin`, then `~/.bin`, then personal and
global `[commands]` exports, in that order. For competing exports within
one scope the smallest ID in lexical order wins. File lookup tries the
exact name and then `.elf`. `which` reports the result; `run` bypasses
built-ins. The current directory is **not** implicitly on the search path.

See [Building Ciel programs](programs.md) for INI syntax, installation,
private libraries, resources, and the libciel API. A running bundle cannot be modified,
renamed or removed until its last process exits.

## Storage

### Install and update Ciel

Boot a trusted Ciel Live CD or raw Live USB. The destination must be a
**different disk**. This is a whole-disk installation, not a
dual-boot partition editor. Back up the target and disconnect any disks
you cannot afford to erase. Installer does a quick format, not a secure wipe.

1. Identify the target by device name and size. Disk Manager can stay
   open. Mounted volumes are allowed; close files on the target first.
   The live medium, the running system and separate protected profiles are
   not install targets. **Ciel installed** marks a previous installation
   on a separate disk. Choose **Reinstall** only to erase that installation,
   including every account and file. To keep them, use **Updater** instead.
2. Open **System > Ciel Installer**, approve the trusted prompt with
   Ctrl+Enter, then choose the disk with the arrows. Select firmware
   (**B**), partition table (**T**) and filesystem (**F**).
   BIOS is the default and supports MBR or GPT. Select **UEFI** for
   64-bit UEFI firmware with Secure Boot off; this selects GPT. Installer
   sizes Boot from the loader and kernel; Ciel, apps and personal files
   share the remaining partition.
3. Review the partition sizes. **All existing partitions will be lost.**
   Type the displayed device name and choose Install. After checking the
   ISO, Installer syncs and unmounts the target's volumes. If a file is
   open, close it and retry; Installer will not force an unmount. Wait
   for completion, shut down, remove the Live media and boot the new disk.
4. On the first boot, **Ciel Setup** asks you to create the administrator.
   Choose English (US) or Spanish (ES) from **Keyboard** (F2), or type
   `us` or `es` in text mode. This sets the keyboard for the password
   fields, subsequent logins and the new user's desktop. Changing the
   layout clears any passwords already typed in the graphical form.
   Enter a lowercase username (start with a letter; digits, `_` and `-`
   are also accepted after that) and confirm a password of 4-127 printable
   ASCII characters. Setup opens your session directly. Future boots use
   the regular login screen. The text console follows the same flow.
   No user, password or personal file is copied from the Live session.
   Complete setup before leaving the machine unattended. Login does not
   encrypt the volume.

To reuse a previous installation as an ordinary data disk, boot Live,
select **Offline Ciel** in Disk Manager and choose **Disk > Remove Ciel**.
Confirm the device name. This removes **all partitions and accounts**,
not just the bootloader. It is not a secure wipe. Choose **New volume**
and **Quick** to format the freed space; the full empty-disk check will
detect remaining file data. Reinstalling directly does not require this step.

To update, boot the **new** Live medium, open **System > Ciel Updater**
and confirm the offline installation. Updater checks the ISO before writing,
updates the factory files in `/system` and `/apps` in place and writes
the new loader and kernel to Boot. It does not format the disk or store
an ISO on it. Accounts, home directories (including `~/.apps`), settings,
shared files and data stay in place. Keep personal files out of the
factory directories, where obsolete files are removed.

Use trusted media: the integrity checks do not authenticate the publisher
or prevent downgrades. Back up important files before updating and keep
the machine powered until completion. There is no rollback copy. If an
update is interrupted, boot the Live medium and run Updater again. A
dirty filesystem may require an offline filesystem check first.
Updater does not repartition older experimental layouts.

The same workflows are available in the text console: `diskman list`,
`installer DEVICE` or `updater DEVICE`. They require the same
administrator approval and typing the target name again. The source is
the running Live image, not an ISO file selected inside a running installation.
`installer DEVICE` prompts for firmware, table (when applicable) and
filesystem. You can also specify them directly, e.g. `installer ata0 gpt ext4 uefi`
or `installer ata0 mbr exfat bios`. Updater reads
the existing settings and does not change the table or filesystem.

| System + data | When available |
| --- | --- |
| EXT2 | Default. Unix modes and links, no journal. |
| EXT4 | At least 16 MiB, including a 4 MiB journal. |
| FAT16 | Up to 2047 MiB. |
| FAT32 | From 33 MiB to just below 2 TiB. |
| exFAT | Removable storage with large files and 64-bit sector addresses. |
| NTFS | Ciel-managed NTFS 3.1 only, 64 MiB to 8 TiB. See restrictions below. |

The system files must also fit. FAT, exFAT and Ciel NTFS have no Unix permissions,
hard links or symlinks. FAT16/32 files must be smaller than 4 GiB. Ciel still
requires login, but another OS can read the account files. Prefer EXT
for private homes. Do not use Windows or another OS to modify an installed
NTFS root. Changes to its managed layout can prevent Ciel from mounting it.

Supported targets have writable 512-byte sectors and flush support. A
legacy BIOS must support extended disk reads. The kernel must detect the
controller at boot. USB or SD support depends on both, not just the
connector. For example, the tested SeaBIOS cannot read the boot sector
of a 4 TiB USB disk, even though the kernel can access it from a CD.
Boot starts at sector 64. The root starts at the next MiB boundary after
the boot payload and gets the remaining whole MiB. With the current
kernel, Boot fits within the first MiB. Installer uses
GPT at 2 TiB and above instead of truncating the disk to MBR addressing.
GPT reserves 33 sectors for its backup. An EXT2 or EXT4 root must fit
the 32-bit block count (up to 16777215 MiB with 4 KiB blocks).
Larger targets are rejected, not silently shortened. If a future kernel
outgrows Boot, Updater refuses it without changing the layout.

### Create an account volume

Ciel boots from the CD and stores account data on a separate disk.
The following commands run on the host. Install `e2fsprogs` for `mkfs.ext2`
or `mkfs.ext4`.
Use a new filename outside `build/` so `make clean` cannot erase your data.
The [creation tool](../tools/create_data.py) refuses existing paths.

Create the disk once. The tool prompts for each password and prints the
filesystem UUID. Enter 4 to 127 printable ASCII characters, or leave
both password prompts empty to allow anyone to log in to that account
with an empty field. This never bypasses another account's password.

```sh
data_uuid=$(python3 tools/create_data.py "$HOME/ciel-data.img" \
    --user "alice:admins:Alice Example" --user "bob:users:Bob Example" \
    --tip "alice:Our first campsite")
```

For automatic journal recovery, add `--journal` **when creating a new
image** (at least 32 MiB). This selects a restricted 4 KiB EXT4 layout
instead of EXT2. It does not convert an existing image. On startup Ciel
checks the selected UUID, profile marker and journal before checkpointing
committed changes. Incomplete transactions are discarded. This protects
filesystem transactions, not unsaved application buffers, and does not
enable arbitrary Linux EXT4 profiles.

Build an ISO for that UUID and attach both images to QEMU:

```sh
make installed-iso DATA_UUID="$data_uuid" &&
qemu-system-i386 -m 8 -vga std -boot d -cdrom build/ciel-installed.iso \
    -drive file="$HOME/ciel-data.img",format=raw,if=ide,index=0
```

Use `--user NAME[:GROUP[:DISPLAY]]` once per account, up to 32. The
default group is `users`; `admins` may also write `/config` and `/data`.
All programs started by an administrator inherit those rights. Use a
regular account for daily work. `--disable NAME` reserves a disabled
account without a usable password. Names start with a lowercase letter
and contain up to 31 lowercase letters, digits, hyphens or underscores.
Display names use up to 47 printable ASCII characters. To change users,
reboot. Apart from first-boot setup, account creation and password changes
are not available in Ciel.

On an installed account, use **Settings > Users > My tip** to edit your
own password hint. Choose **Apply** to save, or clear the field and apply
to remove it. The optional `--tip "NAME:TEXT"` sets the initial hint.
Hints are public after a failed attempt. Use up to 48 printable ASCII
characters and never include your password.

### Reuse or update a profile

To restart, reuse the same ISO and disk. To update Ciel, rebuild only the
ISO. Recover the UUID from the offline image if needed:

```sh
data_uuid=$(blkid -s UUID -o value "$HOME/ciel-data.img")
make installed-iso DATA_UUID="$data_uuid"
```

If the disk is missing, ambiguous or invalid, Ciel opens a locked recovery
console instead of signing in as `sammy`. It accepts `mem`, `reboot` and
`shutdown`. For a temporary live session, boot the standard ISO separately.

Only use trusted images. A UUID identifies a volume but cannot authenticate
its contents. Sign-in does not protect against offline reads or changes.
Run `sync` and shut down from Ciel before detaching the disk. After an
unclean stop, check it offline with `e2fsck -fn`. The EXT2 profile has no journal or
automatic repair.

For a disposable profile **with the public Live login**, use
`python3 tools/create_data.py IMAGE --live` and pass the printed UUID
to `make data-iso DATA_UUID=...`. This produces `build/ciel-data.iso`.

### Disk Manager

Open **Settings > Disks** or run `diskman`. The list and disk map share
the selection. Click a partition, its parent disk or an unallocated region;
right-click or press **Shift+F10** for its commands and properties.
**F10** opens the Disk, Volume and View menus. View can hide the map.
The legend distinguishes read-only, writable,
offline, unallocated, reserved and repair states. **F5** refreshes the list.
Use the arrow keys or wheel to move through disks. Number keys 1-4
invoke the available actions in context menu order, excluding Properties.

Only members of `admins` can approve disk access. The system asks once per
instance, not once per command. **Ctrl+Enter** grants disk management until
exit; **Esc**, plain **Enter** or a timeout leave the app in view-only mode.
Approval does not lock a disk. Disk Manager, Installer and Updater can stay
open together. While an operation edits a disk, other tools can still work
on different disks. This is not a password challenge. The public Live account is an administrator;
do not rely on a public demo session to protect attached data.

In the text console, use `diskman list` for inspection without a prompt or
`diskman shell` for multiple operations with one approval. Use `help` and
`exit` inside Diskman. For a single command, prefix the following with
`diskman` and replace `DEVICE` with a name from `list`:

| Command | Effect |
| --- | --- |
| `mount DEVICE` / `unmount DEVICE` | Attach read-only / sync and detach an idle filesystem |
| `rw DEVICE` / `ro DEVICE` | Allow writes for the login session / sync and return to read-only |
| `remember DEVICE Work` / `forget DEVICE` | Save `/volumes/Work` for all users / remove the saved name for next mount |
| `create DEVICE MIB LABEL [FORMAT] [MODE] [mbr\|gpt] [--no-mount]` | Create a partition; default to `fat16`, `full`, MBR for new disks and immediate read-only mounting |
| `media ask` / `media ro` / `media ignore` | Ask before mounting newly attached storage, mount it read-only, or leave it unmounted |
| `delete DEVICE` | Remove an unmounted Ciel partition after confirming the target; this is not a secure erase |

Writes enabled with `rw` apply to **all applications in the current session**,
not just Diskman. Close open files before switching modes or unmounting.
All partitions on a disk must be unmounted before editing the table.
Creation supports new disks or Ciel's own MBR and GPT layouts with
512-byte sectors. Use GPT and EXT2/4 for space beyond the MBR limit
of 2 TiB minus one sector. MBR allows four primary
partitions; GPT allows 128. The first MiB is reserved. GPT also reserves
33 sectors at the end for the backup table and header. Sizes are rounded
down to whole MiB. **Mount** alone never formats a disk.

On a fresh 2 GiB disk, right-click **Uninitialized > New volume**. Check
the device and available space. Enter a label such as `DATA` and a size
up to 2047 MiB for MBR or 2046 MiB for GPT. Use **Tab** and the arrow keys
or click the radio buttons. Existing tables cannot be converted in place.

| Filesystem | Volume size | Typical use |
| --- | --- | --- |
| `fat16` | 4-2047 MiB | Small removable disks |
| `fat32` | 33 MiB and up | Larger disks shared with other systems |
| `ext2` | 4-16777215 MiB | Native links and Unix filesystem tools |
| `ext4` | 4-16777215 MiB | 4 MiB internal JBD2 journal from 16 MiB up; smaller volumes have no journal |
| `exfat` | 4 MiB and up | Removable storage, including files larger than 4 GiB |
| `ntfs` | 64-16384 MiB | Experimental Ciel-managed data volumes; see limits below |

**Full** reads the entire new disk and refuses nonzero data before writing.
On a Ciel MBR or GPT it checks readability of the selected free region instead.
**Esc** cancels during the scan. This is not a secure erase.
**Quick** writes only filesystem metadata and the partition table. On a new
disk it checks the first MiB plus 4 KiB and the last 32 KiB, not the rest.
Unrecognized data elsewhere can be lost. Use this only for known empty
or disposable space. Confirm with **Format** or **Ctrl+Enter**, or type
the device name in the CLI. Example: `diskman create ata0 2047 DATA ext2 quick`.
For GPT on a fresh disk: `diskman create ata0 2046 DATA ext4 quick gpt`.

Leave **Mount at /volumes/DATA** checked to mount immediately in read-only
mode. Conflicting labels receive a suffix. Use **Volume > Enable writes**
to allow changes. Unchecking this option (CLI `--no-mount`) skips the
immediate mount, not normal discovery on the next boot.

Labels use up to 11 uppercase letters, digits or underscores. The command
uses the largest eligible region; the map also lets you choose a specific
region. Foreign tables including GPT are never rewritten. Back up important
data first; partition edits are not power-loss atomic.

Remembered names use letters, digits, `_` and `-` (up to 31 characters).
They are machine settings, not part of `desktop.conf`. They survive reboot
with a writable profile disk and last only until shutdown with RAMFS.
At boot Ciel still discovers supported volumes automatically, read-only.
The saved name overrides the detected name only for a unique matching
identity and an unused destination. It never restores write access.

### Removable media

`make run` creates or reuses a sparse FAT32 image at `build/ciel-usb.img`.
Put files in `build/usb-root/` before launch to copy them to the image
using `mtools`. Override these paths with `USB_IMAGE` and `USB_SOURCE`.
**Disk Manager > Media** controls what happens when a device is connected
after login. Administrators can choose **Ask on connection** (default),
**Mount read-only**, or **Leave unmounted**. The shell displays the prompt
in graphics or text mode; use Ctrl+Enter to mount or Esc to decline. It
expires after 30 seconds. Ordinary accounts cannot approve new mounts.
This per-user preference (`media=0`, `1` or `2` in `desktop.conf`) does not
change boot discovery or grant write access. Always unmount before unplugging.

USB mass storage is supported on direct UHCI, EHCI and xHCI root ports.
SD cards can also use a compatible PCI SDHCI slot. IDE and AHCI optical
drives read ISO 9660, Joliet and UDF data discs. UDF requires a single
physical partition with 2048-byte blocks; a bridge to ISO 9660 is not
required. No audio tracks or DVD video playback. See
[supported controllers](live.md#pc-device-coverage).

Direct volumes and MBR, extended MBR and GPT partitions can expose FAT16,
FAT32, exFAT, EXT2, EXT4 and NTFS. Use disposable media for the new
writers and keep backups. They are not general-purpose repair tools.

- **exFAT:** 512-byte sectors, one FAT and a contiguous allocation bitmap.
  No TexFAT. Uninitialized file ranges read as zeroes. Unmount cleanly;
  after interruption use `fsck.exfat` offline before enabling writes.
- **EXT4:** Diskman's journaled format uses 4 KiB blocks and up to 340
  extents per file. The smaller journal-free format supports four.
  Clean Linux layouts with 64-byte group descriptors or metadata checksums
  are read-only. Indexed directories and general Linux journal recovery
  are not supported. Recover incompatible dirty volumes on Linux.
- **NTFS:** Diskman's 3.1 format uses 512-byte sectors, 1 KiB file records
  and 4 KiB indexes. New volumes provide 4032 records for system and user
  objects combined, up to 12 index blocks per subdirectory, one fixed root
  index block and one contiguous allocation per file. Earlier Ciel data
  volumes keep their original 192 records and single-leaf directories. A
  directory or file can run out of space before the disk is full. Do not
  delete the root's `$Ciel` recovery stream. Foreign NTFS volumes and
  layouts modified by other systems may be readable but cannot be safely
  written by this driver. Windows log replay, sparse, compressed and
  encrypted files, attribute lists and reparse points are not supported.

External mounts default to read-only. Files lists them under
`/volumes` using a label, GPT name or `Storage`, with suffixes for duplicates.
Mount names are not permanent identities. In the text console, use
`unmount /volumes/Backup` after closing files. See the
[storage contract and limits](../ARCHITECTURE.md#storage-contract).

## Testing

`make test` runs the host tests with ASan and UBSan when available.
`make check` also boots QEMU, checks the production image and exercises
the kernel self-test and userspace probes on `build/ciel-test.iso`.
The HTTPS test uses the host `openssl` command to create an ephemeral
test CA and local server. It does not require public network access.

For a desktop change, start with the production ISO:

```sh
make
python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8
```

The test opens Terminal and starts audio playback. The test image adds
window isolation and editor checks:

```sh
make build/ciel-test.iso
python3 tests/qemu/qemu_test.py --iso build/ciel-test.iso --mem 8 --probes
```

Run `make storage-test` separately. In addition to dosfstools, mtools,
e2fsprogs and xorriso, install exfatprogs and genisoimage. The NTFS
scenarios need `mkfs.ntfs`, `ntfscp`, `ntfscat`, `ntfsfix` and
`ntfsresize` from the ntfs-3g tools. All images are disposable.
All QEMU scenarios share QMP port `4455`.

Use `make live-memory` to compare boots with and without a 16 MiB optional
resource, and `make -j16 verify-reproducible` to compare the kernel ELF and
ISO from two clean staging directories without deleting existing builds.
The second build uses the C locale to check for locale-dependent link order.
