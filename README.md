<p align="center">
  <img src="media/banner.svg" alt="CareOS" width="100%">
</p>

<p align="center">
  <img alt="x86_64" src="https://img.shields.io/badge/arch-x86__64-2A1B4E?style=flat-square&labelColor=0A0D20">
  <img alt="Language" src="https://img.shields.io/badge/written%20in-C%20%2B%20assembly-FF7A59?style=flat-square&labelColor=0A0D20">
  <img alt="Boot" src="https://img.shields.io/badge/boot-GRUB%20Multiboot2-7C6CFF?style=flat-square&labelColor=0A0D20">
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/github/license/Fishyyyttv/CareOS?style=flat-square&labelColor=0A0D20"></a>
</p>

<p align="center">
  A 64-bit operating system written from scratch in C and assembly: its own kernel, window manager,
  desktop shell, apps, web browser engine, and a friendly desktop assistant called <b>Pip</b>.<br>
  It boots with GRUB, draws everything itself on a linear framebuffer, and runs in QEMU or VirtualBox.
</p>

<p align="center">
  <img src="media/desktop.webp" alt="The spatial desktop: windows laid out on an endless canvas" width="100%">
</p>

---

## The spatial desktop

Windows live on an endless canvas instead of a fixed screen. Zoom out to see everything, fly to a window, and keep
separate **Flows** (Develop, Study, ...) that remember what was open in each.

- Scroll on empty space to zoom at the pointer, middle-drag to pan, `Ctrl+Right` for the next Flow
- Frosted glass, soft shadows, rounded corners and spring-based motion, all drawn in software at 60 fps in VirtualBox
- CareShell: the top bar, a tool rail, the command bar (`Ctrl+Space`), a Home folder on the desktop and widgets
- A rest screen with a slowly drifting clock when you step away
- The classic, opaque desktop is still one switch away in Settings, pixel for pixel the same as before

<table>
  <tr>
    <td width="50%"><img src="media/looks.webp" alt="Settings > Appearance with Looks" width="100%"></td>
    <td width="50%"><img src="media/rest.webp" alt="The rest screen" width="100%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Settings > Appearance: Looks, accents and wallpapers</sub></td>
    <td align="center"><sub>The rest screen</sub></td>
  </tr>
</table>

**Make it yours**
- **Looks**: Dusk, Daylight, Aurora, Ember, Paper and more. Rest the pointer on one to preview it, click to keep it
- Every colour, radius, blur and font token can be changed one by one, and saved or shared as a look pack
- Colours picked from your wallpaper, your own pictures as backgrounds, moving backgrounds
- Widgets you can add, move and write yourself

**Editing, menus and windows**
- Select text with the mouse in every app: drag, double-click for a word, triple-click for a line, Shift+click or
  Shift+arrows to extend. `Ctrl+C`, `Ctrl+X`, `Ctrl+V`, `Ctrl+Z`, `Ctrl+Y` and `Ctrl+A` work everywhere text can be typed
- In the Terminal, `Ctrl+C` copies when something is selected and stops the running command otherwise
- Right-click menus: Cut, Copy, Paste and Undo on text, a window menu on every title bar, and on the desktop
  **New** (folder, text file, note), **Change background**, tidy up, select all windows and more
- Drag a box on the desktop to select windows, then drag any of them to move the whole group
- Right-drag a box and pick an app: it opens at exactly that size and place
- Content grows with the window: stretch a window on the canvas and its text and controls get bigger with it, so a
  window enlarged while zoomed out stays readable. Hold Shift to resize without scaling, or pick a size from the
  title bar's **Content size** menu

<table>
  <tr>
    <td width="50%"><img src="media/desk-menu.webp" alt="The desktop menu with New" width="100%"></td>
    <td width="50%"><img src="media/desk-box.webp" alt="Right-drag a box to open an app in it" width="100%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Right-click the desktop</sub></td>
    <td align="center"><sub>Right-drag a box, then pick the app to open there</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="media/select-text.webp" alt="A word selected in Notes at 200 %" width="100%"></td>
    <td width="50%"><img src="media/content-size.webp" alt="The window menu with Content size" width="100%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Select, copy and paste anywhere, here in Notes at 200 %</sub></td>
    <td align="center"><sub>The window menu, with Content size</sub></td>
  </tr>
</table>

---

## Meet Pip

<table>
  <tr>
    <td width="50%" valign="top">
      <img src="media/pip-chat.gif" alt="Asking Pip to open Notes" width="100%">
    </td>
    <td width="50%" valign="top">
      <img src="media/pip-chat.webp" alt="Pip's Home with the chat panel" width="100%">
    </td>
  </tr>
</table>

Pip lives by the dock: he idles, wanders, naps and reacts to what you do. Click him to open his Home and chat.
He works with no network at all.

- Does real things: opens apps, jumps to a Settings page, finds files, switches dark/light mode, locks the screen, and reports the time, memory, network and open windows
- Restyles the desktop when you ask: "use the aurora look", "make it darker and calmer"
- Explains how CareOS works: packages, Terminal commands, the Care language, shortcuts, workspaces
- Asks before anything risky, never deletes files, and says so when something is not supported yet
- Turn him on or off, hide him, reduce animations or silence his tips in **Settings > Pip**; choices are saved per user

<table>
  <tr>
    <td width="50%"><img src="media/pip-settings.webp" alt="Settings > Pip" width="100%"></td>
    <td width="50%"><img src="media/pip-theme.webp" alt="Pip switching the desktop to the Aurora look" width="100%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Settings > Pip</sub></td>
    <td align="center"><sub>"Use the aurora look"</sub></td>
  </tr>
</table>

---

## The desktop and apps

<table>
  <tr>
    <td width="50%"><img src="media/files.webp" alt="Files" width="100%"></td>
    <td width="50%"><img src="media/browser.webp" alt="Browser" width="100%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Files</sub></td>
    <td align="center"><sub>Browser, on the native Weave engine</sub></td>
  </tr>
  <tr>
    <td colspan="2"><img src="media/terminal.webp" alt="Terminal" width="100%"></td>
  </tr>
  <tr>
    <td colspan="2" align="center"><sub>Terminal</sub></td>
  </tr>
</table>

**Desktop**
- The spatial canvas above, or the classic glass-style shell with a menu bar, dock, Control Center, notifications and widgets
- Dark, light and auto themes, accent colours, wallpapers, real blurred glass
- Window manager with snapping, four workspaces (`Ctrl+1`..`Ctrl+4`), animations and a lock screen
- Accounts with sign-in, guest sessions and per-user settings

**Apps**

| App | What it does |
|---|---|
| Terminal | Shell with `ls`, `cd`, `cat`, `ping`, `carepkg`, `care`, history and Tab completion |
| Files | Browse folders on the ext2 disk |
| Notes | Markdown notes saved in your home folder |
| Editor | Write and run scripts in the **Care** language |
| Browser | Firefox with the Linux disk, or the native Weave engine with HTML, CSS, layout, forms, JavaScript (QuickJS) and video, including Media Source streaming |
| Packages | Install, update and remove `.care` packages |
| Settings | Network, display, appearance, sound, notifications, date and time, accounts, storage, Pip |
| System Monitor, Network Monitor, Calculator, Clock, Paint, Users | The everyday tools |
| Maze, 3D demo, DOOM | Games and demos (DOOM is optional, see below) |

**Under the hood**
- x86_64 long mode, paging, a scheduler, syscalls and ring 3 user programs
- ATA disk driver, ext2 filesystem, VFS
- e1000 and VirtIO network drivers with an IP stack, a DHCP client and TLS
- Graphics: VMSVGA in VirtualBox, a VirtIO-GPU 2D driver in QEMU (`-vga virtio`) that sends only the changed parts of each frame, and a plain framebuffer everywhere else, all behind one present backend
- AC'97 sound
- Software-rendered UI: custom vector icons, runtime fonts, an integer rasterizer for Pip
- Host-side unit tests for the pure logic (`make host-test`)

---

## Linux programs on CareOS

CareOS is not a Linux distribution: there is no Linux kernel in it. Its own kernel understands the system calls that
Linux programs make, and its own window manager speaks Wayland, so programs made for Linux open as ordinary CareOS
windows next to the built-in apps. They need the Linux disk (below), which holds the libraries such programs expect.

- **Firefox** is the default browser when the Linux disk is there; the built-in Weave browser is when it is not
- **An app installer**: `care install discord`, `spotify`, `vscode`, `claude`, `chrome`, `signal`, a `.deb` file, or
  most packages from Debian. `care search`, `care list`, `care update` and `care remove` do the rest
- **Programs save in your CareOS folders**, and VS Code opens and saves with the CareOS file picker
- **Sound, several processors at once, copy and paste, full screen** all go through CareOS
- **Flows**: each Flow is a desktop of its own, and an app can have windows in several

**Programming**

| Type this in the Terminal | You get |
|---|---|
| `python3` | Python, already there. `care install pip` adds pip and venv |
| `care install node` | Node.js with npm and npx, for example `npx create-next-app@latest` and `npm run dev` |
| `care install gcc` | C and C++ with make |
| `care install go`, `rust`, `java`, `ruby`, `php`, `lua`, `haskell` | The language of that name |
| `care install vscode` | Visual Studio Code, with a working terminal in it |

The Terminal hands lines with pipes, `&&` or `>` to bash, and names the command to type when something is missing.

What does not work: programs that need the graphics card, 32-bit programs, and programs that need Linux kernel modules.

---

## Build and run

You need `gcc`, `nasm`, `make`, `grub-mkrescue` (with `xorriso`) and `qemu-system-x86_64`. On Windows, use WSL.

```bash
./setup.sh        # installs dependencies on Debian/Ubuntu, builds, and launches QEMU
# or, by hand:
make              # builds careos.iso and the disk image
make run          # boots it in QEMU
make host-test    # runs the unit tests on your host compiler
```

Other targets: `make run-1080p`, `make run-kvm`, `make run-whpx`, `make run-nowindow`.

DOOM is optional, and CareOS builds without it: the DOOM entry then opens a window that says how to add it.
To include it, put the doomgeneric sources in `doomgeneric/` (from [ozkl/doomgeneric](https://github.com/ozkl/doomgeneric))
and your own `DOOM1.WAD` in the repository root, then build again. Neither is included. `make NODOOM=1` leaves DOOM out
even when both are there.

The Linux disk is optional too. `make linux-root` (as root, on Debian or Ubuntu) builds it from Debian's packages; see
`tools/linux-root/build.sh`. Attach it as the second disk.

To try it in VirtualBox, create a 64-bit "Other" VM, attach `careos.iso`, and use an Intel PRO/1000 network adapter.

---

## Repository layout

| Path | Contents |
|---|---|
| `boot/`, `kernel/`, `drivers/`, `net/` | Boot code, kernel, hardware drivers, network stack |
| `gui/` | Window manager, compositor, UI kit, fonts, icons, and `gui/pip/` (Pip) |
| `apps/` | The built-in applications |
| `kernel/linux/`, `gui/wl/` | Linux programs: system calls, sound, files; and their windows (Wayland) |
| `web/` | The browser engine and its vendored third-party libraries |
| `shell/`, `include/` | Text shell fallback, headers, minimal libc |
| `tests/` | Host unit tests and ring 3 test programs |
| `tools/` | Asset and font generators, QEMU helpers |
| `iso/` | GRUB configuration for the boot image |

---

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Licensed under the terms in [LICENSE](LICENSE).
