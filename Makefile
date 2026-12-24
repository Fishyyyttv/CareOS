CC        := gcc
.DEFAULT_GOAL := all
LD        := ld
NASM      := nasm
QEMU      := qemu-system-x86_64

GCC_INC   := $(shell gcc -print-file-name=include 2>/dev/null)
LIBGCC    := $(shell gcc -print-libgcc-file-name 2>/dev/null)

# Build-time switches. Defaults give a normal desktop build.
#   SMOKE=1         run the ring-3 smoke tests at boot (they can page-fault
#                   and reboot under QEMU TCG, so they are opt-in)
#   QA_AUTOLOGIN=1  skip the login gate (headless QA only -- never ship)
#   PERF_BENCH=1    run the 10 s compositor benchmark 3 s after the desktop
#   QA_LAYOUT=1     cycle every app at its minimum size for screenshots
#   QA_SLOWJS=1     page scripts get 20x the time (QEMU without acceleration is ~30x slower than a PC)
#   QA_REST=1       the rest screen after 15 idle seconds, not five minutes (headless QA only)
SMOKE        ?= 0
QA_AUTOLOGIN ?= 0
PERF_BENCH   ?= 0
QA_LAYOUT    ?= 0
QA_SLOWJS    ?= 0
# opt-in switches from merged patches (all default OFF)
# BLK_SELFTEST=1: write/readback self-test of every block device at boot
# SMP=0: one processor only (kernel/smp.c)
# USB_TEST=1: USB boot self-test + HID tracing, 2 = shutdown after USB init, 3 = reboot after USB init
# FS_SELFTEST=1: run tests/fs_selftest.c at boot
BLK_SELFTEST ?= 0
SMP          ?= 1
USB_TEST     ?= 0
FS_SELFTEST  ?= 0
QA_SCRIPTAPP ?= 0
QA_LINUX_TERM ?= 0
QA_STORE     ?= 0
QA_LESSON    ?= 0
GPU_PRESENT  ?= 1
GMR_PRESENT  ?= 0
GMR_SCREEN   ?= 0
GMR_DIAG     ?= 0
BUILD_DEFS :=
ifeq ($(SMOKE),0)
BUILD_DEFS += -DCAREOS_SKIP_SMOKE_TESTS
endif
ifneq ($(QA_LESSON),0)
BUILD_DEFS += -DCAREOS_QA_LESSON=$(QA_LESSON)
endif
ifneq ($(QA_STORE),0)
BUILD_DEFS += -DCAREOS_QA_STORE=$(QA_STORE)
endif
LINUX_SELFTEST ?= 0
ifeq ($(LINUX_SELFTEST),1)
BUILD_DEFS += -DCAREOS_LINUX_SELFTEST
endif
ifeq ($(QA_SCRIPTAPP),1)
BUILD_DEFS += -DCAREOS_QA_SCRIPTAPP
endif
ifeq ($(QA_LINUX_TERM),1)
BUILD_DEFS += -DCAREOS_QA_LINUX_TERM
endif
ifeq ($(QA_WL),1)
BUILD_DEFS += -DCAREOS_QA_WL
endif
QA_WEB ?= 0
ifeq ($(QA_WEB),1)
BUILD_DEFS += -DCAREOS_QA_WEB -DCAREOS_HEAPCHECK
endif
ifeq ($(QA_AUTOLOGIN),1)
BUILD_DEFS += -DCAREOS_QA_AUTOLOGIN
endif
ifeq ($(QA_SLOWJS),1)
BUILD_DEFS += -DWEB_SLOW_CPU=20
endif
BUILD_DEFS += -DGPU_PRESENT_DEFAULT=$(GPU_PRESENT)
BUILD_DEFS += -DGMR_PRESENT_DEFAULT=$(GMR_PRESENT)
BUILD_DEFS += -DGMR_SCREEN_ID=$(GMR_SCREEN)u
ifeq ($(GMR_DIAG),1)
BUILD_DEFS += -DGMR_DIAG
endif
ifeq ($(PERF_BENCH),1)
BUILD_DEFS += -DCAREOS_PERF_BENCH_AT_BOOT
endif
QA_REST ?= 0
ifeq ($(QA_REST),1)
BUILD_DEFS += -DCAREOS_QA_REST
endif
PERF_HUD ?= 0
NO_PARTIAL ?= 0
ifeq ($(NO_PARTIAL),1)
BUILD_DEFS += -DCAREOS_NO_PARTIAL_FRAMES
endif
ifeq ($(PERF_HUD),1)
BUILD_DEFS += -DCAREOS_PERF_HUD_AT_BOOT
endif
QA_PIP_SHEET ?= 0
ifeq ($(QA_PIP_SHEET),1)
BUILD_DEFS += -DCAREOS_QA_PIP_SHEET
endif
ifeq ($(BLK_SELFTEST),1)
BUILD_DEFS += -DCAREOS_BLK_SELFTEST
endif
ifeq ($(SMP),1)
BUILD_DEFS += -DCAREOS_SMP
endif
ifeq ($(QA_LAYOUT),1)
BUILD_DEFS += -DCAREOS_QA_LAYOUT
endif
# CRASH_TEST=1 adds a test-only syscall that faults in ring 0 (crash-isolation tests)
CRASH_TEST ?= 0
ifeq ($(CRASH_TEST),1)
BUILD_DEFS += -DCAREOS_CRASH_TEST
endif
ifneq ($(USB_TEST),0)
BUILD_DEFS += -DCAREOS_USB_TEST=$(USB_TEST)
endif
# make FS_SELFTEST=1: run tests/fs_selftest.c at boot (trash/backup/config/fsck), PASS/FAIL on serial.
ifeq ($(FS_SELFTEST),1)
BUILD_DEFS += -DCAREOS_FS_SELFTEST
endif

KERN_CFLAGS := -MMD -MP -m64 -ffreestanding -fno-stack-protector -fno-pie -fno-pic \
               -nostdlib -nostdinc -isystem $(GCC_INC) -O2 -g \
               -Iinclude -Iinclude/libc -Igui -Igui/pip -Iweb/engine -Iweb/third_party -fno-builtin \
               -mno-red-zone -mno-mmx -mno-sse -mno-sse2 $(BUILD_DEFS)

APP_CFLAGS  := -MMD -MP -m64 -ffreestanding -fno-stack-protector -fno-pie -fno-pic \
               -nostdlib -nostdinc -isystem $(GCC_INC) -O2 \
               -Iinclude -Iinclude/libc -Igui -Igui/pip -fno-builtin \
               -mno-red-zone

CFLAGS      := $(KERN_CFLAGS)
# optional: make AUDIO_CFLAGS=-DAUDIO_SELFTEST  -> boot-time audio self-test (see CHANGES.md)
AUDIO_CFLAGS ?=
kernel/audio.o: CFLAGS += $(AUDIO_CFLAGS)

# Floating point for applications (apps/). SSE is enabled at boot (CR4.OSFXSR)
# and the scheduler fxsave/fxrstor's every task on every switch, so FP state
# survives preemption. Kernel, driver and GUI code keep -mno-sse, so interrupt
# handlers never touch XMM registers and never need to save them.
# -mincoming-stack-boundary=3: kernel stacks are only guaranteed 8-byte
# aligned, so let gcc realign wherever SSE spills need 16.
FP_CFLAGS   := $(filter-out -mno-mmx -mno-sse -mno-sse2,$(KERN_CFLAGS)) \
               -msse2 -mfpmath=sse -mincoming-stack-boundary=3
DOOM_CFLAGS := $(APP_CFLAGS) -DDOOMGENERIC_RESX=640 -DDOOMGENERIC_RESY=400

DOOM_EXCLUDE := doomgeneric/doomgeneric/doomgeneric_allegro.c \
                doomgeneric/doomgeneric/doomgeneric_emscripten.c \
                doomgeneric/doomgeneric/doomgeneric_linuxvt.c \
                doomgeneric/doomgeneric/doomgeneric_sdl.c \
                doomgeneric/doomgeneric/doomgeneric_soso.c \
                doomgeneric/doomgeneric/doomgeneric_sosox.c \
                doomgeneric/doomgeneric/doomgeneric_win.c \
                doomgeneric/doomgeneric/doomgeneric_xlib.c \
                doomgeneric/doomgeneric/i_allegromusic.c \
                doomgeneric/doomgeneric/i_allegrosound.c \
                doomgeneric/doomgeneric/i_sdlmusic.c \
                doomgeneric/doomgeneric/i_sdlsound.c \
                doomgeneric/doomgeneric/i_cdmus.c \
                doomgeneric/doomgeneric/dummy.c

DOOM_DIR  := doomgeneric/doomgeneric
# DOOM is optional: it is built only when the doomgeneric submodule is checked
# out and DOOM1.WAD is in the repository root. Otherwise a stand-in app says how
# to add it, and an empty WAD blob is linked. NODOOM=1 leaves it out on purpose.
ifeq ($(NODOOM)$(wildcard DOOM1.WAD)$(wildcard doomgeneric/doomgeneric/doomgeneric.h),DOOM1.WADdoomgeneric/doomgeneric/doomgeneric.h)
HAVE_DOOM := 1
DOOM_SRC  := $(filter-out $(DOOM_EXCLUDE), $(wildcard doomgeneric/doomgeneric/*.c))
DOOM_APP  := apps/app_doom.c
else
HAVE_DOOM :=
DOOM_SRC  :=
DOOM_APP  := apps/app_doom_none.c
endif

LDFLAGS   := -m elf_x86_64 -T kernel.ld
NASMFLAGS := -f elf64

DISK      := careos.img
DISK_MB   = 4096
# Must equal CAREOS_DISK_RESERVED_SECTORS in include/kernel.h
# (HOMEFS 96 + SETTINGS 4 + USERDB 8). If these disagree, the ext2 filesystem
# overlaps the reserved tail where homefs/settings/userdb live.
DISK_RESERVED_SECTORS := 108

# Display backend. sdl gives a predictable pointer grab (click the window to
# grab, Ctrl+Alt+G to release) and a fullscreen toggle (Ctrl+Alt+F). Override
# with e.g. `make run QEMU_DISPLAY=gtk` if your QEMU build has no SDL support.
QEMU_DISPLAY ?= sdl

# Acceleration backend for the default `run` target. Multi-threaded TCG is pure
# software emulation, so it works everywhere -- including inside a nested VM
# where hardware virtualisation is unavailable -- and, unlike the single-thread
# TCG that QEMU picks by default, it spreads the emulated CPU work across the
# -smp cores below. That single change is the biggest desktop-smoothness win on
# a machine without hardware acceleration. On a bare-metal Linux host prefer
# `make run-kvm`; on bare-metal Windows prefer `make run-whpx`.
QEMU_ACCEL ?= tcg,thread=multi

# -machine pc,usb=off   forces PS/2 mouse on IRQ12. CareOS has no USB stack, so a
#                       usb-tablet would NOT work; the PS/2 mouse is RELATIVE and
#                       only moves the cursor once QEMU has grabbed the pointer.
# -display $(QEMU_DISPLAY)  window that captures the mouse (Ctrl+Alt+G releases)
# -drive                4GB disk image so ATA driver finds a drive
# -serial stdio         boot stage logs in your terminal
# -m 4096M / -smp 4     4 GB RAM and 4 vCPUs is already generous for CareOS;
#                       the desktop's memory footprint is tens of MB, so raising
#                       these further does not reduce lag. Keep them as-is.
QEMUBASE  := -m 4096M -smp 4 -cpu max -cdrom careos.iso -no-reboot -serial stdio -vga std \
             -machine pc,usb=off -display $(QEMU_DISPLAY) \
             -drive file=$(DISK),format=raw,if=ide,index=0 \
             -netdev user,id=net0 -device e1000,netdev=net0

ASM_SRC   := boot/boot.asm

C_SRC     := kernel/kernel.c       \
             kernel/klog.c         \
             kernel/cpustat.c      \
             kernel/gdt_idt.c      \
             kernel/memory.c       \
             kernel/heap.c         \
             kernel/paging.c       \
             kernel/fb_wc.c        \
             kernel/mb2mmap.c      \
             kernel/vfs.c          \
             kernel/scheduler.c    \
             kernel/smp.c          \
             kernel/syscall.c      \
             kernel/syscall_ui.c   \
             kernel/ipc.c          \
             kernel/audio.c        \
             drivers/audio_hw.c    \
             apps/audio_cmds.c     \
             kernel/cred.c         \
             kernel/users.c        \
             kernel/settings.c     \
             kernel/account_rules.c \
             kernel/kfmt.c         \
             kernel/power.c        \
             kernel/acpi.c         \
             drivers/usb/xhci.c    \
             kernel/appdb.c        \
             kernel/carepkg.c      \
             kernel/pkgrepo_net.c  \
             apps/pkgrepo.c        \
             kernel/elf.c          \
             kernel/elf_image.c    \
             kernel/native.c       \
             kernel/linux/lx_elf.c kernel/linux/lx_stack.c kernel/linux/lx_entry.c \
             kernel/linux/lx_exec.c kernel/linux/lx_sys_proc.c kernel/linux/lx_run.c \
             kernel/linux/lx_mm.c kernel/linux/lx_vm.c kernel/linux/lx_signal.c kernel/linux/lx_proc.c kernel/linux/lx_futex.c kernel/linux/lx_quick.c kernel/linux/lx_lock.c kernel/linux/lx_pipe.c kernel/linux/lx_poll.c kernel/linux/lx_timer.c kernel/linux/lx_notify.c kernel/linux/lx_pty.c kernel/linux/lx_side.c kernel/linux/lx_sock.c kernel/linux/lx_sock_unix.c kernel/linux/lx_kio.c kernel/linux/lx_sock_inet.c kernel/linux/lx_netif.c kernel/linux/lx_crash.c kernel/linux/lx_vdso.c kernel/pageref.c kernel/linux/lx_sys_mem.c kernel/linux/lx_sys_file.c kernel/linux/lx_vfs.c kernel/linux/lx_fs_disk.c kernel/linux/lx_fs_careos.c kernel/linux/lx_pgtree.c kernel/linux/lx_fs_tmp.c kernel/linux/lx_fs_home.c kernel/linux/lx_fs_apps.c kernel/linux/lx_dl.c kernel/linux/lx_sound.c kernel/linux/pulse.c kernel/linux/portal.c kernel/linux/lx_fs_synth.c \
             kernel/fs/mkfs.c kernel/fs/ext2v.c kernel/fs/ext2w.c kernel/fs/pcache.c kernel/fs/lxdisk.c \
             kernel/crash.c        \
             tests/native_smoke.c  \
             tests/ipc_smoke.c     \
             tests/fs_selftest.c   \
             kernel/ext2.c         \
             kernel/fsck.c         \
             kernel/recovery.c     \
             kernel/pipe.c         \
             kernel/carevm.c       \
             kernel/spectrum.c     \
             kernel/store_list.c   \
             kernel/store.c        \
             kernel/timeline_core.c\
             kernel/kbd_layout.c   \
             kernel/carehub_cfg.c  \
             kernel/vfs_atomic.c   \
             kernel/trust_codec.c  \
             kernel/trustlog.c     \
             kernel/care_lang.c    \
             kernel/rc_care.c      \
             drivers/vga.c         \
             drivers/timer.c       \
             drivers/keyboard.c drivers/keyraw.c \
             drivers/rtc.c         \
             drivers/pci.c         \
             drivers/pci_claim.c   \
             drivers/vesa.c        \
             drivers/svga_fifo.c   \
             drivers/svga_cmd.c    \
             drivers/vmsvga.c      \
             drivers/speaker.c     \
             drivers/storage/ata.c \
             drivers/storage/blk.c \
             drivers/storage/ahci.c \
             drivers/storage/virtio_blk.c \
             drivers/storage/nvme.c \
             drivers/virtio_pci.c  \
             drivers/virtio_gpu.c drivers/vgpu_cmd.c \
             drivers/net/virtio_net.c \
             drivers/net/e1000.c   \
             net/net.c             \
             net/dhcp.c            \
             net/inet.c            \
             net/inet_glue.c       \
             net/sha256.c          \
             net/aes_gcm.c         \
             net/x25519.c          \
             net/tls.c             \
             net/pki.c             \
             net/pki_roots.c       \
             shell/shell.c         \
             gui/gfx.c             \
             gui/blit.c            \
             gui/scale.c           \
             gui/shadow.c          \
             gui/wcache.c          \
             gui/surface.c         \
             gui/camera.c          \
             gui/flight.c          \
             gui/canvas.c          \
             gui/region.c          \
             gui/mip.c             \
             gui/inputq.c          \
             gui/latecursor.c      \
             gui/layers.c          \
             gui/cwidget.c         \
             gui/wsource.c         \
             gui/wdraw.c gui/vfont.c gui/vtext.c gui/livewall.c gui/image_photo.c gui/looks.c gui/looks_apply.c gui/rest_path.c \
             gui/render_backend.c \
             gui/widgethost.c      \
             gui/flowmap.c         \
             gui/shellguard.c      \
             gui/careshell.c       \
             gui/curtain.c         \
             gui/bootline.c        \
             gui/wallpics.c        \
             gui/damage.c          \
             gui/aa.c              \
             gui/inspect.c         \
             gui/nightlight.c      \
             gui/textbuf.c         \
             gui/perf_stats.c      \
             gui/perf.c            \
             gui/image.c           \
             gui/image_bmp.c       \
             gui/image_tga.c       \
             gui/image_qoi.c       \
             gui/resource_cache.c  \
             gui/resource_boot.c   \
             gui/icon.c            \
             gui/font.c            \
             gui/fonts/font_jetbrains_mono.c \
             gui/fonts/font_jetbrains_mono_bold.c \
             gui/fonts/font_classic.c \
             gui/fonts/font_ibm_plex_mono.c \
             gui/fonts/font_ibm_plex_mono_bold.c \
             gui/fonts/font_ibm_plex_sans.c \
             gui/fonts/font_ibm_plex_sans_bold.c \
             gui/fonts/font_onest.c \
             gui/fonts/font_onest_bold.c \
             gui/fonts/font_onest_semibold.c \
             gui/fonts/font_onest_s115.c gui/fonts/font_onest_semibold_s115.c gui/fonts/font_onest_bold_s115.c \
             gui/fonts/font_onest_s130.c gui/fonts/font_onest_semibold_s130.c gui/fonts/font_onest_bold_s130.c \
             gui/fonts/font_bricolage_head.c \
             gui/fonts/font_bricolage_bold.c \
             gui/fonts/font_bricolage_xbold.c \
             gui/fonts/font_bricolage_clock.c \
             gui/font_roles.c      \
             gui/prefs_codec.c gui/userprefs.c gui/a11y.c \
             gui/appguard.c        \
             gui/ui.c              \
             gui/ui_glyph.c        \
             gui/ui_glyph_raster.c \
             gui/ui_icons.c        \
             gui/nx_icons.c        \
             gui/nx_icon_data.c    \
             gui/notify.c          \
             gui/mixer.c      \
             gui/dialog.c     \
             gui/screenshot.c \
             gui/shellext.c   \
             gui/glass.c           \
             gui/frost.c           \
             gui/shadow9.c         \
             gui/spring.c          \
             gui/motion.c          \
             gui/desktops.c        \
             gui/flows.c           \
             gui/snapmath.c gui/barpeek.c gui/winfit.c gui/flowsave.c gui/wm_session.c gui/snap_assist.c gui/alttab.c gui/hang.c \
             gui/shellprefs.c      \
             gui/hue.c             \
             gui/overview_layout.c \
             gui/overview.c        \
             gui/pip/pip_raster.c  \
             gui/pip/pip_art.c     \
             gui/pip/pip_brain.c   \
             gui/pip/pip_sprite.c  \
             gui/pip/pip.c         \
             gui/pip/pip_desktop.c \
             gui/pip/pip_assist.c  \
             gui/pip/pip_chat.c    \
             gui/pip/pip_actions.c \
             gui/pip/pip_diag.c    \
             gui/pip/pip_actions_builtin.c gui/pip/pip_look.c \
             gui/careflow/careflow.c \
             gui/careflow/careflow_runner.c \
             gui/session/common.c \
             gui/session/boot.c \
             gui/session/login.c \
             gui/session/signup.c \
             gui/session/power.c \
             gui/session/onboarding.c \
             gui/theme.c           \
             gui/theme_pkg.c       \
             gui/palette.c gui/look.c gui/theme_build.c \
             gui/timeline.c        \
            gui/care_wallpaper.c  \
             gui/launcher.c        \
             gui/mouse.c           \
             gui/wm.c              \
             gui/clipboard.c \
             gui/ctxmenu.c gui/tedit.c gui/textglue.c gui/deskdrag.c gui/pickfile.c gui/admin.c gui/png_write.c gui/cscale.c \
             gui/clip_wire.c \
             gui/dnd.c \
             gui/dnd_wire.c \
             gui/fassoc.c \
             gui/wl/wl_core.c gui/wl/wl_surface.c gui/wl/wl_xdg.c gui/wl/wl_seat.c gui/wl/wl_keymap.c gui/wl/wl_careos.c gui/wl/dentry.c gui/wl/wl_apps.c gui/wl/wl_downloads.c gui/wl/wl_portal.c gui/wl/wl_qa.c gui/webopen.c gui/weburl.c gui/disksetup.c \
             gui/fassoc_ui.c \
             gui/taskbar.c         \
             gui/widget.c          \
             gui/widgets.c         \
             gui/gui.c             \
             apps/apps.c           \
             apps/app_terminal.c   \
             apps/term_layout.c    \
             apps/term_cmds.c      \
             apps/settings_index.c \
             apps/usearch.c        \
             gui/usearch_ui.c      \
             apps/search_core.c    \
             apps/notif_prefs.c    \
             gui/search_glue.c     \
             gui/notif_center.c    \
             apps/care_syntax.c    \
             apps/notes_md.c       \
             apps/store_model.c    \
             apps/catalog.c        \
             apps/app_timeline.c   \
             apps/app_themestudio.c\
             apps/app_notes.c      \
             apps/draft_codec.c apps/drafts.c \
             apps/app_files.c      \
             apps/app_sysmon.c     \
             apps/fileops.c apps/fpath.c apps/files_jobs.c apps/files_places.c apps/monstat.c \
             apps/app_calc.c       \
             apps/calc_engine.c    \
             apps/cal_model.c      \
             apps/clock_tools.c    \
             apps/app_calendar.c   \
             apps/app_about.c      \
             apps/app_settings.c   \
             apps/app_browser.c    \
             apps/http_parse.c     \
             apps/browser_fetch.c  \
             apps/audio_dec.c      \
             apps/media_play.c     \
             apps/av_play.c        \
             apps/fetch_token.c    \
             apps/app_pkgmgr.c     \
             apps/app_script.c     \
             apps/app_editor.c     \
             apps/app_paint.c      \
             apps/app_photos.c     \
             apps/app_clock.c      \
             apps/app_netmon.c     \
             apps/app_users.c      \
             apps/app_help.c       \
             apps/app_maze.c       \
             apps/app_3d.c         \
             $(DOOM_APP)       \
             apps/app_pip.c        \
             apps/app_careflow.c   \
             apps/appmanifest.c    \
             apps/applife.c        \
             careui/careui.c       \
             kernel/libc_shim.c

WEB_SRC   := $(wildcard web/engine/*.c) $(shell find web/third_party/lexbor -name '*.c')
WEB_SRC   += $(addprefix web/third_party/quickjs/,quickjs.c libregexp.c libunicode.c dtoa.c)
WEB_SRC   += $(shell find web/third_party/webp/src -name '*.c')
WEB_SRC   := $(filter-out web/engine/math.c,$(WEB_SRC)) $(wildcard web/third_party/musl-math/*.c)
WEB_OBJ   := $(WEB_SRC:.c=.o)
# FFmpeg decoders (video, AAC, Opus, Vorbis) for apps/av_play.c: only the files
# listed in careos_srcs.txt, configured by hand (config.h) -- see its README.
FF_DIR    := web/third_party/ffmpeg
FF_SRC    := $(addprefix $(FF_DIR)/,$(shell cat $(FF_DIR)/careos_srcs.txt)) web/third_party/ffmpeg_shim.c
FF_OBJ    := $(FF_SRC:.c=.o)
WEB_FONT_SRC := fonts/IBMPlexSans-Regular.ttf fonts/IBMPlexSans-Bold.ttf \
                fonts/IBMPlexMono-Regular.ttf fonts/IBMPlexMono-Bold.ttf
WEB_FONT_OBJ := web/font_sans.o web/font_sans_bold.o web/font_mono.o web/font_mono_bold.o web/font_fallback.o
# Text at any size (gui/vfont.c): static cuts made by tools/cut-fonts.py.
WEB_FONT_SRC += $(wildcard fonts/scaled/*.ttf)
WEB_FONT_OBJ += $(patsubst fonts/scaled/%.ttf,web/vf_%.o,$(wildcard fonts/scaled/*.ttf))

ASM_OBJ   := $(ASM_SRC:.asm=.o)
C_OBJ     := $(C_SRC:.c=.o)
C_OBJ     += kernel/quickjs_platform.o
C_OBJ     += tests/web_smoke.o
DOOM_OBJ  := $(DOOM_SRC:.c=.o)

# Baked GUI assets. The icon theme is rendered offline by tools/gen-icons.py
# into one .cra archive and linked in with objcopy, exactly like DOOM1.WAD --
# /system is an in-memory VFS rebuilt every boot, so system artwork cannot live
# on disk. gui/resource_boot.c publishes it into the VFS at gui_init().
ICON_ARCHIVE := assets/careos-icons.cra

# System sounds: the user's recordings (AUDIOS/*.mp3, copied to assets/sounds)
# as raw 48 kHz stereo s16le PCM made by tools/gen-sounds.sh, committed, and
# linked in as snd_<name>_start/_end. kernel/audio.c plays them; they are the
# only sounds CareOS makes.
SOUND_NAMES := startup notify error screenshot tick battery
SOUND_OBJ   := $(patsubst %,assets/sounds/%.pcm.o,$(SOUND_NAMES))

# The app store catalog: every .care file in store/, concatenated and linked in
# (like DOOM1.WAD). kernel/store.c unpacks it to /system/store at boot.
STORE_PKGS   := $(sort $(wildcard store/*.care))
STORE_BUNDLE := store/catalog.bundle

# The widgets CareOS comes with: "=== name" and the file, one after the other.
# gui/widgethost.c puts them into /system/widgets.
WIDGET_FILES  := $(sort $(wildcard widgets/*.cwidget))
WIDGET_BUNDLE := widgets/builtin.bundle

# apps/ objects are built with FP_CFLAGS (see above). Changing this set
# requires rebuilding those objects: make clean, or rm apps/*.o.
FP_OBJ    := $(patsubst %.c,%.o,$(filter apps/%.c,$(C_SRC)))
$(FP_OBJ): CFLAGS := $(FP_CFLAGS)
gui/scale.o gui/mip.o gui/frost.o gui/flight.o gui/palette.o gui/vfont.o gui/livewall.o: CFLAGS := $(FP_CFLAGS)
tests/web_smoke.o: CFLAGS := $(FP_CFLAGS) -DLEXBOR_STATIC
$(WEB_OBJ): CFLAGS := $(FP_CFLAGS) -Iweb/engine -Iweb/third_party -DLEXBOR_STATIC -DNDEBUG $(if $(filter 1,$(QA_SLOWJS)),-DWEB_SLOW_CPU=20,)
$(filter web/third_party/quickjs/%,$(WEB_OBJ)): CFLAGS += -DCAREOS -D__STDC_NO_ATOMICS__=1
$(filter web/third_party/webp/%,$(WEB_OBJ)): CFLAGS += -Iweb/third_party/webp -U__SSE2__ -U__SSE4_1__ -U__AVX2__ -w
$(filter web/third_party/musl-math/%,$(WEB_OBJ)): CFLAGS += -Iweb/third_party/musl-math -Dhidden= -ffp-contract=off
$(FF_OBJ): CFLAGS = $(FP_CFLAGS) -fbuiltin -I$(FF_DIR) -I$(@D)/.. -DHAVE_AV_CONFIG_H -std=c17 -fno-math-errno -fno-signed-zeros -w \
                   -include web/third_party/ffmpeg_careos.h
apps/av_play.o: CFLAGS += -I$(FF_DIR)
web/third_party/ffmpeg_shim.o: CFLAGS += -fno-builtin
web/engine/js.o: web/engine/js_prelude.h
web/engine/js_prelude.h: web/engine/prelude.js web/host/gen_prelude.sh
	bash web/host/gen_prelude.sh
ALL_OBJ   := $(ASM_OBJ) $(C_OBJ) $(WEB_OBJ) $(FF_OBJ) $(WEB_FONT_OBJ) $(DOOM_OBJ) tests/ring3_exit.bin.o tests/ring3_isolate_a.bin.o tests/ring3_isolate_b.bin.o DOOM1.WAD.bin.o $(ICON_ARCHIVE).o $(STORE_BUNDLE).o $(WIDGET_BUNDLE).o $(SOUND_OBJ) kernel/linux/vdso/vdso.so.o

.PHONY: all run run-1080p run-kvm run-whpx run-nowindow debug clean clean-all help disk reset-disk test-elfs format-disk host-test

all: $(DISK) careos.iso

# Create a blank disk image for ATA (use make format-disk for ext2)
$(DISK):
	@echo "  DISK  creating $(DISK_MB)MB disk image..."
	@truncate -s $(DISK_MB)M $(DISK)
	@echo "  DISK  $(DISK) ready"

%.o: %.asm
	@echo "  NASM  $<"
	$(NASM) $(NASMFLAGS) -o $@ $<

doomgeneric/doomgeneric/%.o: doomgeneric/doomgeneric/%.c
	@echo "  CC    $< (DOOM)"
	$(CC) $(DOOM_CFLAGS) -c -o $@ $<

kernel/libc_shim.o: kernel/libc_shim.c
	@echo "  CC    $< (SHIM)"
	$(CC) $(DOOM_CFLAGS) -c -o $@ $<

# The library every Linux program finds in its memory (the vDSO): user code, a file in the kernel.
kernel/linux/vdso/vdso.so: kernel/linux/vdso/vdso.c kernel/linux/vdso/vdso.lds kernel/linux/lx_vdso.h
	@echo "  VDSO  $@"
	@gcc -m64 -O2 -fPIC -ffreestanding -fno-stack-protector -fno-builtin -fcf-protection=none -Wall -Wextra -nostdlib -shared -Wl,-T,kernel/linux/vdso/vdso.lds \
	  -Wl,-soname=linux-vdso.so.1 -Wl,--hash-style=both -Wl,--build-id=sha1 -Wl,-Bsymbolic -Wl,-z,max-page-size=4096 -Wl,--no-undefined -Wl,--eh-frame-hdr -o $@ $<
kernel/linux/vdso/vdso.so.o: kernel/linux/vdso/vdso.so
	@objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_kernel_linux_vdso_vdso_so_start=lx_vdso_start --redefine-sym _binary_kernel_linux_vdso_vdso_so_end=lx_vdso_end $< $@
web/font_sans.o: fonts/IBMPlexSans-Regular.ttf
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_fonts_IBMPlexSans_Regular_ttf_start=web_font_sans_start \
	  --redefine-sym _binary_fonts_IBMPlexSans_Regular_ttf_end=web_font_sans_end $< $@
web/font_sans_bold.o: fonts/IBMPlexSans-Bold.ttf
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_fonts_IBMPlexSans_Bold_ttf_start=web_font_sans_bold_start \
	  --redefine-sym _binary_fonts_IBMPlexSans_Bold_ttf_end=web_font_sans_bold_end $< $@
web/font_mono.o: fonts/IBMPlexMono-Regular.ttf
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_fonts_IBMPlexMono_Regular_ttf_start=web_font_mono_start \
	  --redefine-sym _binary_fonts_IBMPlexMono_Regular_ttf_end=web_font_mono_end $< $@
web/font_mono_bold.o: fonts/IBMPlexMono-Bold.ttf
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_fonts_IBMPlexMono_Bold_ttf_start=web_font_mono_bold_start \
	  --redefine-sym _binary_fonts_IBMPlexMono_Bold_ttf_end=web_font_mono_bold_end $< $@
web/vf_%.o: fonts/scaled/%.ttf
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_fonts_scaled_$*_ttf_start=vf_$*_start \
	  --redefine-sym _binary_fonts_scaled_$*_ttf_end=vf_$*_end $< $@
web/font_fallback.o: fonts/Unifont.otf
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_fonts_Unifont_otf_start=web_font_fallback_start \
	  --redefine-sym _binary_fonts_Unifont_otf_end=web_font_fallback_end $< $@

%.o: %.c
	@echo "  CC    $<"
	$(CC) $(CFLAGS) -c -o $@ $<

# Rebuild objects that read BUILD_DEFS whenever the flag set changes.
.build-defs: FORCE
	@echo '$(BUILD_DEFS)' | cmp -s - $@ || echo '$(BUILD_DEFS)' > $@
web/engine/js.o kernel/kernel.o gui/gui.o gui/perf.o gui/gfx.o drivers/vmsvga.o apps/app_script.o apps/app_editor.o gui/session/login.o gui/pip/pip.o gui/pip/pip_desktop.o: .build-defs
drivers/usb/xhci.o drivers/storage/blk.o kernel/smp.o tests/fs_selftest.o: .build-defs
.PHONY: FORCE
FORCE:

# Header dependency tracking. Without this, editing a header (e.g. the
# fs_node_t layout in include/kernel.h) rebuilds nothing, and stale objects
# get linked against new ones with mismatched struct layouts.
DEP_FILES := $(ALL_OBJ:.o=.d)
-include $(DEP_FILES)

# The token rule: no colour is written down outside gui/theme_defaults.h.
build/.colors-ok: $(wildcard gui/*.[ch] gui/*/*.[ch] apps/*.[ch] kernel/recovery.c kernel/care_lang.c) tools/check-colors.py
	@$(PYTHON) tools/check-colors.py
	@mkdir -p build && touch $@

kernel/kernel.elf: build/.colors-ok $(ALL_OBJ)
	@echo "  LD    kernel.elf"
	$(LD) $(LDFLAGS) -o $@ $(ALL_OBJ) $(LIBGCC)
	@echo "  Size: $$(du -h $@ | cut -f1)"


# Linux guest test programs (docs/superpowers/plans/2026-12-20-linux-phase1-hello.md).
# LINUX_TESTS=1 puts tests/linux/bin/* on the ISO as careos-linux:<name> modules.
LINUX_TESTS ?= 0
.PHONY: linux-tests linux-stage
linux-tests:
	@bash tests/linux/build.sh
ifeq ($(LINUX_TESTS),1)
linux-stage: linux-tests
	@bash tools/stage-linux.sh tests/linux/bin/*
else
linux-stage:
	@bash tools/stage-linux.sh
endif

# The Linux guest root disk (Debian packages; opt-in, needs network and root):
# writes /mnt/d/careos_work/linux-root/careos-linux.img. See tools/linux-root/build.sh.
.PHONY: linux-root
linux-root:
	@bash tools/linux-root/build.sh $(if $(UPDATE),--update)

.PHONY: native-apps
native-apps:
	$(MAKE) -C sdk APP=hello
	$(MAKE) -C sdk APP=wc
	python3 tools/stage-native.py sdk/build/hello.elf sdk/build/wc.elf

ISO_LABEL := $(shell sed -n 's/^\#define CAREOS_ISO_LABEL *"\(.*\)"/\1/p' include/version.h)

careos.iso: kernel/kernel.elf iso/boot/grub/grub.cfg native-apps linux-stage version-check
	@echo "  ISO   building ($(ISO_LABEL))..."
	@mkdir -p iso/boot/grub
	@objcopy --strip-debug kernel/kernel.elf iso/boot/kernel.elf
	@echo "  ELF   $$(du -h kernel/kernel.elf | cut -f1) -> $$(du -h iso/boot/kernel.elf | cut -f1) on the ISO (debug info kept in kernel/kernel.elf for gdb)"
	@grub-mkrescue -o careos.iso iso/ -- -volid $(ISO_LABEL) 2>&1 | grep -v "^$$" || \
	 grub2-mkrescue -o careos.iso iso/ -- -volid $(ISO_LABEL) 2>&1 | grep -v "^$$"

# No user-visible version string may bypass include/version.h. Comments
# (the "CareOS v9 -- file.c" headers) are fine; quoted strings are not.
.PHONY: version-check
version-check:
	@if grep -rnI --include='*.c' --include='*.h' -E '"[^"]*(CareOS 10|CareOS v9|v9\.0|Version 9\.0|Version 10 )[^"]*"' \
	     apps gui kernel drivers net lib 2>/dev/null; then \
	   echo "version-check: stale version strings above; use include/version.h"; exit 1; fi
	@echo "  ISO: $$(du -h careos.iso | cut -f1)"

run: $(DISK) careos.iso
	$(QEMU) $(QEMUBASE) -accel $(QEMU_ACCEL)

# Boots straight into fullscreen. Click once to grab the mouse; Ctrl+Alt+F
# toggles fullscreen at any time, Ctrl+Alt+G releases the pointer grab.
run-1080p run-fullscreen: $(DISK) careos.iso
	$(QEMU) $(QEMUBASE) -accel $(QEMU_ACCEL) -full-screen

# Hardware acceleration on a bare-metal Linux host (KVM). Not available inside a
# nested VM unless the outer hypervisor exposes nested virtualisation.
run-kvm: $(DISK) careos.iso
	$(QEMU) $(QEMUBASE) -accel kvm -cpu host

# Hardware acceleration on a bare-metal Windows host (Windows Hypervisor
# Platform). Enable "Windows Hypervisor Platform" in Windows Features first.
# kernel-irqchip=off is required for WHPX. Like KVM, this needs real (or nested)
# virtualisation; if it errors, fall back to the default `make run` (MTTCG).
run-whpx: $(DISK) careos.iso
	$(QEMU) $(QEMUBASE) -accel whpx,kernel-irqchip=off

# Headless: no window, serial only (mouse will not work but good for testing)
run-nowindow: $(DISK) careos.iso
	$(QEMU) -m 1024M -cdrom careos.iso -nographic -no-reboot \
	        -machine pc,usb=off \
	        -drive file=$(DISK),format=raw,if=ide,index=0 \
	        -netdev user,id=net0 -device e1000,netdev=net0

debug: $(DISK) careos.iso
	$(QEMU) $(QEMUBASE) -s -S &
	gdb -ex "target remote :1234" \
	    -ex "symbol-file kernel/kernel.elf" \
	    -ex "break kernel_main" \
	    -ex "continue"

format-disk:
	@rm -f $(DISK); truncate -s $(DISK_MB)M $(DISK)
	@blocks=$$(( $(DISK_MB) * 1024 - ($(DISK_RESERVED_SECTORS) / 2) )); \
	mkfs.ext2 -F -O ^resize_inode -b 1024 -I 128 -L "CareOS" $(DISK) $$blocks
	@echo "Disk formatted: $(DISK_MB)MB ext2"

reset-disk: format-disk

tests/ring3_exit.o: tests/ring3_exit.asm
	nasm -f elf64 -o tests/ring3_exit.o tests/ring3_exit.asm

tests/ring3_exit: tests/ring3_exit.o
	ld -m elf_x86_64 -Ttext 0x8000000000 -o tests/ring3_exit tests/ring3_exit.o

tests/ring3_fault.o: tests/ring3_fault.asm
	nasm -f elf64 -o tests/ring3_fault.o tests/ring3_fault.asm

tests/ring3_fault: tests/ring3_fault.o
	ld -m elf_x86_64 -Ttext 0x8000000000 -o tests/ring3_fault tests/ring3_fault.o

# Convert ring3_exit ELF to a linkable object so it can be embedded in the kernel
tests/ring3_exit.bin.o: tests/ring3_exit
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 tests/ring3_exit tests/ring3_exit.bin.o

tests/ring3_isolate_a.o: tests/ring3_isolate_a.asm
	nasm -f elf64 -o tests/ring3_isolate_a.o tests/ring3_isolate_a.asm

tests/ring3_isolate_a: tests/ring3_isolate_a.o
	ld -m elf_x86_64 -Ttext 0x8000000000 -o tests/ring3_isolate_a tests/ring3_isolate_a.o

tests/ring3_isolate_a.bin.o: tests/ring3_isolate_a
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 tests/ring3_isolate_a tests/ring3_isolate_a.bin.o

tests/ring3_isolate_b.o: tests/ring3_isolate_b.asm
	nasm -f elf64 -o tests/ring3_isolate_b.o tests/ring3_isolate_b.asm

tests/ring3_isolate_b: tests/ring3_isolate_b.o
	ld -m elf_x86_64 -Ttext 0x8000000000 -o tests/ring3_isolate_b tests/ring3_isolate_b.o

tests/ring3_isolate_b.bin.o: tests/ring3_isolate_b
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 tests/ring3_isolate_b tests/ring3_isolate_b.bin.o

# Embed the baked icon/wallpaper archive into the kernel binary.
#
# objcopy derives its symbol names from the path as written on the command line,
# so assets/careos-icons.cra becomes _binary_assets_careos_icons_cra_start --
# which is what gui/resource_boot.c declares. Moving or renaming the archive
# means renaming those externs too.
#
# Two objcopy flags beyond what DOOM1.WAD needs, because this blob is bigger
# and never written to:
#   --rename-section  moves it from .data (objcopy's default for -I binary)
#                     into .rodata, where kernel.ld already has a slot. The
#                     archive is mounted read-only and borrowed in place by
#                     image_decode_cri(), so nothing may write to it.
#   --add-section     supplies the empty .note.GNU-stack that modern ld wants;
#                     without it the link warns that the stack is executable.
$(STORE_BUNDLE): $(STORE_PKGS)
	@echo "  BUNDLE $(words $(STORE_PKGS)) store packages"
	cat $(STORE_PKGS) > $@

$(WIDGET_BUNDLE): $(WIDGET_FILES)
	@echo "  BUNDLE $(words $(WIDGET_FILES)) widgets"
	for f in $(WIDGET_FILES); do echo "=== $$(basename $$f .cwidget)"; cat $$f; done > $@

$(WIDGET_BUNDLE).o: $(WIDGET_BUNDLE)
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 \
	        --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	        --add-section .note.GNU-stack=/dev/null \
	        $(WIDGET_BUNDLE) $@

$(STORE_BUNDLE).o: $(STORE_BUNDLE)
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 \
	        --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	        --add-section .note.GNU-stack=/dev/null \
	        $(STORE_BUNDLE) $@

$(ICON_ARCHIVE).o: $(ICON_ARCHIVE)
	@echo "  EMBED $(ICON_ARCHIVE) ($$(du -h $(ICON_ARCHIVE) | cut -f1))"
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 \
	        --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	        --add-section .note.GNU-stack=/dev/null \
	        $(ICON_ARCHIVE) $@

# A checkout with no baked theme still has to link. This writes a valid, empty
# archive (16-byte header, zero entries); resource_boot.c sees the size and
# leaves the desktop on its vector glyphs. Run `make icons` to build the real
# one -- and note this rule does NOT overwrite an existing archive, because the
# real one is a committed build artefact.
$(ICON_ARCHIVE):
	@mkdir -p $(dir $@)
	@printf 'CRA1\000\000\000\000\020\000\000\000\000\000\000\000' > $@
	@echo "  STUB  $@ (empty icon theme -- run 'make icons' to bake the real one)"

# Bake the icon theme from upstream SVG sources. Needs a Python with Pillow and
# an SVG renderer; see tools/gen-icons.py --help and docs/graphics-assets.md.
# Offline step, like tools/gen-font.py: run it, commit the result.
#
#   make icons ICON_SOURCES="../papirus-icon-theme ../Tela-icon-theme"
#   make icons ICON_SOURCES=../papirus-icon-theme ICON_WALLPAPER=art/bg.png
PYTHON        ?= python3
ICON_SOURCES  ?=
ICON_WALLPAPER ?=

.PHONY: icons
icons:
	@test -n "$(ICON_SOURCES)$(ICON_WALLPAPER)" || { \
	  echo "usage: make icons ICON_SOURCES=\"<theme-dir> [<theme-dir>...]\" [ICON_WALLPAPER=<image>]"; \
	  echo "see docs/graphics-assets.md for where to get the themes"; exit 1; }
	$(PYTHON) tools/gen-icons.py \
	    $(foreach s,$(ICON_SOURCES),--source $(s)) \
	    $(if $(ICON_WALLPAPER),--wallpaper $(ICON_WALLPAPER),) \
	    --out $(ICON_ARCHIVE)
	@$(MAKE) --no-print-directory $(ICON_ARCHIVE).o

# Embed DOOM1.WAD directly into the kernel binary
assets/sounds/%.pcm.o: assets/sounds/%.pcm
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 	        --rename-section .data=.rodata,alloc,load,readonly,data,contents 	        --add-section .note.GNU-stack=/dev/null 	        --redefine-sym _binary_assets_sounds_$*_pcm_start=snd_$*_start 	        --redefine-sym _binary_assets_sounds_$*_pcm_end=snd_$*_end $< $@

ifeq ($(HAVE_DOOM),1)
DOOM1.WAD.bin.o: DOOM1.WAD .doom-state
	@echo "  EMBED DOOM1.WAD ($$(du -h DOOM1.WAD | cut -f1))"
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 DOOM1.WAD DOOM1.WAD.bin.o
else
# Same symbols, 4 zero bytes (objcopy refuses an empty file): the kernel only
# loads a WAD larger than 4 bytes, so it skips this one.
DOOM1.WAD.bin.o: .doom-state
	@echo "  EMBED (no DOOM1.WAD)"
	@mkdir -p build/nowad && printf '\0\0\0\0' > build/nowad/DOOM1.WAD
	cd build/nowad && objcopy -I binary -O elf64-x86-64 -B i386:x86-64 DOOM1.WAD ../../DOOM1.WAD.bin.o
endif
# Changes only when DOOM is switched on or off, so the blob is rebuilt then.
.doom-state: FORCE
	@[ "$$(cat .doom-state 2>/dev/null)" = "doom=$(HAVE_DOOM)" ] || echo "doom=$(HAVE_DOOM)" > .doom-state

test-elfs: tests/ring3_exit tests/ring3_fault tests/ring3_isolate_a tests/ring3_isolate_b

# Host unit tests (host gcc, not the kernel toolchain). Register a test by
# adding HT_SRC_<name> := <sources under test> and appending <name> to
# HOST_TESTS; the test file is tests/host/test_<name>.c.
HOST_TEST_DIR := build/host
HOST_CFLAGS   := -O1 -g -Wall -Wextra -Iinclude -Idrivers -Igui -Igui/pip -Igui/careflow -Iapps -Ikernel -DHOST_TEST \
                 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
                 -fno-omit-frame-pointer
HT_SRC_qoi    := gui/image_qoi.c
HT_SRC_perf_stats := gui/perf_stats.c
HT_SRC_calc_engine := apps/calc_engine.c
HT_SRC_keychord :=
HT_SRC_blit := gui/blit.c
HT_SRC_scale := gui/scale.c
HT_SRC_fb_wc := kernel/fb_wc.c
HT_SRC_surface := gui/surface.c
HT_SRC_camera := gui/camera.c
HT_SRC_flight := gui/flight.c gui/camera.c
$(HOST_TEST_DIR)/test_flight: HOST_LIBS := -lm
HT_SRC_palette := gui/palette.c
HT_SRC_look := gui/look.c gui/theme_pkg.c
HT_SRC_theme_build := gui/theme_build.c gui/palette.c gui/look.c gui/theme_pkg.c
HT_SRC_region := gui/region.c
HT_SRC_layers := gui/layers.c
HT_SRC_flowmap := gui/flowmap.c
HT_SRC_shellguard := gui/shellguard.c
HT_SRC_curtain := gui/curtain.c
HT_SRC_bootline := gui/bootline.c
HT_SRC_cwidget := gui/cwidget.c
HT_SRC_widgets_shipped := gui/cwidget.c kernel/carevm.c
$(HOST_TEST_DIR)/test_cwidget: gui/cwidget.h
HT_SRC_spectrum := kernel/spectrum.c
$(HOST_TEST_DIR)/test_spectrum: HOST_LIBS := -lm
$(HOST_TEST_DIR)/test_spectrum: kernel/spectrum.h
HT_SRC_dhcp := net/dhcp.c
HOST_TESTS    += inet wl_core keyraw dentry weburl pulse portal png_write
WL_CORE := gui/wl/wl_core.c gui/wl/wl_surface.c gui/wl/wl_xdg.c gui/wl/wl_seat.c gui/wl/wl_keymap.c
HT_SRC_wl_core := $(WL_CORE)
$(HOST_TEST_DIR)/test_wl_core: HOST_CFLAGS += -Igui/wl
$(HOST_TEST_DIR)/test_wl_core: gui/wl/wl_core.h gui/wl/wl_int.h gui/wl/wl_proto.h
HT_SRC_inet := net/inet.c
HT_SRC_keyraw := drivers/keyraw.c
HT_SRC_dentry := gui/wl/dentry.c
HT_SRC_weburl := gui/weburl.c
HT_SRC_pulse := kernel/linux/pulse.c
HT_SRC_portal := kernel/linux/portal.c
HT_SRC_png_write := gui/png_write.c
$(HOST_TEST_DIR)/test_png_write: HOST_LIBS := -lm
$(HOST_TEST_DIR)/test_dentry: gui/wl/dentry.h
$(HOST_TEST_DIR)/test_keyraw: drivers/keyraw.h
$(HOST_TEST_DIR)/test_inet: HOST_CFLAGS += -Inet
$(HOST_TEST_DIR)/test_inet: net/inet.h
$(HOST_TEST_DIR)/test_dhcp: HOST_CFLAGS += -Inet
$(HOST_TEST_DIR)/test_dhcp: net/dhcp.h
HT_SRC_vfont := gui/vfont.c
$(HOST_TEST_DIR)/test_vfont: gui/vfont.h web/third_party/stb_truetype.h
HT_SRC_livewall := gui/livewall.c gui/scale.c
$(HOST_TEST_DIR)/test_livewall: gui/livewall.h
HT_SRC_image_photo := gui/image_photo.c gui/image_qoi.c
HT_SRC_looks := gui/looks.c gui/look.c gui/theme_pkg.c
HT_SRC_rest_path := gui/rest_path.c
$(HOST_TEST_DIR)/test_rest_path: gui/rest_path.h
$(HOST_TEST_DIR)/test_looks: gui/looks.h gui/look.h
HT_SRC_pip_look := gui/pip/pip_look.c gui/looks.c gui/look.c gui/theme_pkg.c
$(HOST_TEST_DIR)/test_pip_look: gui/pip/pip_look.h
HT_SRC_mip := gui/mip.c
HT_SRC_gfx_target := gui/gfx.c gui/image.c gui/blit.c gui/aa.c gui/shadow.c gui/scale.c gui/frost.c gui/shadow9.c gui/glass.c gui/mip.c
$(HOST_TEST_DIR)/test_gfx_target: HOST_CFLAGS := $(filter-out -DHOST_TEST,$(HOST_CFLAGS)) -DPAR_SERIAL -w -fno-builtin -no-pie -Wl,--unresolved-symbols=ignore-all
HT_SRC_disk_choice :=
$(HOST_TEST_DIR)/test_disk_choice: HOST_CFLAGS := $(filter-out -DHOST_TEST,$(HOST_CFLAGS)) -DHOST_SIM -w -fno-builtin -no-pie -Wl,--unresolved-symbols=ignore-all
$(HOST_TEST_DIR)/test_disk_choice: drivers/storage/blk.c
HT_SRC_homestore := kernel/vfs.c kernel/ext2.c kernel/fs/mkfs.c kernel/fsck.c kernel/kfmt.c
$(HOST_TEST_DIR)/test_homestore: HOST_CFLAGS := $(filter-out -DHOST_TEST,$(HOST_CFLAGS)) -DHOST_SIM -w -fno-builtin
$(HOST_TEST_DIR)/test_homestore: kernel/ext2.h include/kernel.h
HT_SRC_inputq := gui/inputq.c
HT_SRC_wcache := gui/wcache.c
HT_SRC_damage := gui/damage.c
HT_SRC_aa := gui/aa.c
HT_SRC_nightlight := gui/nightlight.c
HT_SRC_cal_model := apps/cal_model.c
HT_SRC_shadow := gui/shadow.c
HT_SRC_heap := kernel/heap.c
HT_SRC_textbuf := gui/textbuf.c
HT_SRC_mb2mmap := kernel/mb2mmap.c
HT_SRC_term_layout := apps/term_layout.c
HT_SRC_http_parse := apps/http_parse.c
HT_SRC_fetch_token := apps/fetch_token.c
HT_SRC_netrate :=
HT_SRC_lx_elf := kernel/linux/lx_elf.c
HT_SRC_lx_stack := kernel/linux/lx_stack.c
HT_SRC_lx_mm := kernel/linux/lx_mm.c
$(HOST_TEST_DIR)/test_lx_elf $(HOST_TEST_DIR)/test_lx_stack $(HOST_TEST_DIR)/test_lx_mm: kernel/linux/lx.h
HOST_TESTS    := qoi perf_stats calc_engine keychord blit wcache shadow heap textbuf mb2mmap term_layout http_parse fetch_token netrate
HOST_TESTS    += window_chrome care_wallpaper font_roles ui_icons ui_glyph glass spring account_rules
HOST_TESTS    += damage aa nightlight cal_model
HOST_TESTS    += scale fb_wc surface inputq gfx_target camera flight region mip palette look theme_build
$(HOST_TEST_DIR)/test_audio_mix: kernel/audio.c
HOST_TESTS    += audio_mix audio_slip sched_pick layers flowmap shellguard curtain bootline cwidget spectrum widgets_shipped dhcp vfont livewall image_photo looks pip_look rest_path
HOST_TESTS    += term_cmds settings_index care_syntax notes_md store_model kfmt
HT_SRC_kfmt := kernel/kfmt.c
$(HOST_TEST_DIR)/test_kfmt: kernel/kfmt.h
HOST_TESTS    += pip_raster pip_art pip_brain pip_assist
HOST_TESTS    += pip_actions careflow
HT_SRC_pip_actions := gui/pip/pip_actions.c gui/pip/pip_diag.c
$(HOST_TEST_DIR)/test_pip_actions: gui/pip/pip_actions.h gui/pip/pip_diag.h
HT_SRC_careflow := gui/careflow/careflow.c
$(HOST_TEST_DIR)/test_careflow: gui/careflow/careflow.h
HOST_TESTS    += svga_fifo
HT_SRC_svga_fifo := drivers/svga_fifo.c
HOST_TESTS    += svga_cmd
HOST_TESTS    += lx_elf lx_stack lx_mm pageref ext2v ext2w homestore disk_choice
HT_SRC_ext2v := kernel/fs/ext2v.c
HT_SRC_ext2w := kernel/fs/ext2w.c kernel/fs/ext2v.c
$(HOST_TEST_DIR)/test_ext2v $(HOST_TEST_DIR)/test_ext2w: include/ext2v.h include/ext2v_priv.h include/ext2w.h
HT_SRC_pageref := kernel/pageref.c
$(HOST_TEST_DIR)/test_pageref: include/pageref.h
HT_SRC_svga_cmd := drivers/svga_cmd.c drivers/svga_fifo.c
$(HOST_TEST_DIR)/test_svga_cmd: drivers/svga_cmd.h drivers/svga_fifo.h
HOST_TESTS    += vgpu_cmd
HT_SRC_vgpu_cmd := drivers/vgpu_cmd.c
$(HOST_TEST_DIR)/test_vgpu_cmd: drivers/vgpu_cmd.h
HOST_TESTS    += tedit
HT_SRC_tedit := gui/tedit.c
$(HOST_TEST_DIR)/test_tedit: gui/tedit.h
HOST_TESTS    += cscale
HT_SRC_cscale := gui/cscale.c
$(HOST_TEST_DIR)/test_cscale: gui/cscale.h
$(HOST_TEST_DIR)/test_svga_fifo: drivers/svga_fifo.h
HOST_TESTS    += store_catalog
HT_SRC_store_catalog := kernel/carevm.c
$(HOST_TEST_DIR)/test_store_catalog: kernel/carevm.h $(wildcard store/*.care) apps/app_script.c
HOST_TESTS    += store_list
HT_SRC_store_list := kernel/store_list.c
$(HOST_TEST_DIR)/test_store_list: kernel/store_list.h
HOST_TESTS    += carevm
HT_SRC_carevm := kernel/carevm.c
$(HOST_TEST_DIR)/test_carevm: kernel/carevm.h
HT_SRC_pip_assist := gui/pip/pip_assist.c apps/settings_index.c
$(HOST_TEST_DIR)/test_pip_assist: gui/pip/pip_assist.h apps/settings_index.h
HT_SRC_pip_brain := gui/pip/pip_brain.c
$(HOST_TEST_DIR)/test_pip_brain: gui/pip/pip_brain.h gui/pip/pip_art.h
HT_SRC_pip_art := gui/pip/pip_art.c gui/pip/pip_raster.c
$(HOST_TEST_DIR)/test_pip_art: gui/pip/pip_art.h gui/pip/pip_raster.h
HT_SRC_pip_raster := gui/pip/pip_raster.c
$(HOST_TEST_DIR)/test_pip_raster: gui/pip/pip_raster.h
HT_SRC_store_model := apps/store_model.c
HOST_TESTS    += pkgrepo
HT_SRC_pkgrepo := apps/pkgrepo.c apps/store_model.c
$(HOST_TEST_DIR)/test_pkgrepo: include/pkgrepo.h
HOST_TESTS    += elf_image
HOST_TESTS    += appmanifest applife careui
HT_SRC_appmanifest := apps/appmanifest.c
HT_SRC_applife := apps/applife.c
HT_SRC_careui := careui/careui.c
$(HOST_TEST_DIR)/test_appmanifest: apps/appmanifest.h
$(HOST_TEST_DIR)/test_applife: apps/applife.h
$(HOST_TEST_DIR)/test_careui: careui/careui.h
HT_SRC_elf_image := kernel/elf_image.c
$(HOST_TEST_DIR)/test_elf_image: include/elf_image.h
$(HOST_TEST_DIR)/test_store_model: apps/store_model.h
HT_SRC_notes_md := apps/notes_md.c
$(HOST_TEST_DIR)/test_notes_md: apps/notes_md.h
HT_SRC_care_syntax := apps/care_syntax.c
$(HOST_TEST_DIR)/test_care_syntax: apps/care_syntax.h
HOST_TESTS    += usearch
HT_SRC_usearch := apps/usearch.c
$(HOST_TEST_DIR)/test_usearch: apps/usearch.h
HOST_TESTS    += search_core
HT_SRC_search_core := apps/search_core.c apps/usearch.c apps/settings_index.c apps/cal_model.c
$(HOST_TEST_DIR)/test_search_core: apps/search_core.h apps/usearch.h
HOST_TESTS    += notif_prefs
HT_SRC_notif_prefs := apps/notif_prefs.c
$(HOST_TEST_DIR)/test_notif_prefs: apps/notif_prefs.h
HT_SRC_settings_index := apps/settings_index.c
$(HOST_TEST_DIR)/test_settings_index: apps/settings_index.h
HT_SRC_term_cmds := apps/term_cmds.c
$(HOST_TEST_DIR)/test_term_cmds: apps/term_cmds.h
$(HOST_TEST_DIR)/test_term_layout: apps/term_layout.h
HT_SRC_account_rules := kernel/account_rules.c
HT_SRC_spring := gui/spring.c
HOST_TESTS    += motion
HT_SRC_motion := gui/motion.c gui/spring.c
HOST_TESTS    += desktops
HT_SRC_desktops := gui/desktops.c
HOST_TESTS    += hue
HOST_TESTS    += fileops fpath monstat
HT_SRC_fileops := apps/fileops.c
HT_SRC_fpath := apps/fpath.c
HT_SRC_monstat := apps/monstat.c
$(HOST_TEST_DIR)/test_fileops: apps/fileops.h
$(HOST_TEST_DIR)/test_fpath: apps/fpath.h
$(HOST_TEST_DIR)/test_monstat: apps/monstat.h
HT_SRC_hue := gui/hue.c
HOST_TESTS    += overview_layout snapmath flowsave flows
HT_SRC_flows := gui/flows.c gui/desktops.c
HT_SRC_snapmath := gui/snapmath.c
HOST_TESTS    += barpeek winfit
HT_SRC_barpeek := gui/barpeek.c
HT_SRC_winfit := gui/winfit.c
$(HOST_TEST_DIR)/test_barpeek: gui/barpeek.h
$(HOST_TEST_DIR)/test_winfit: gui/winfit.h
HT_SRC_flowsave := gui/flowsave.c
$(HOST_TEST_DIR)/test_snapmath: gui/snapmath.h
$(HOST_TEST_DIR)/test_flowsave: gui/flowsave.h
HT_SRC_overview_layout := gui/overview_layout.c
$(HOST_TEST_DIR)/test_overview_layout: gui/overview_layout.h gui/desktops.h
$(HOST_TEST_DIR)/test_hue: gui/hue.h
$(HOST_TEST_DIR)/test_desktops: gui/desktops.h
$(HOST_TEST_DIR)/test_motion: gui/motion.h
HT_SRC_glass := gui/glass.c
HOST_TESTS    += frost shadow9
HT_SRC_frost := gui/frost.c gui/glass.c gui/mip.c gui/scale.c
HT_SRC_shadow9 := gui/shadow9.c
$(HOST_TEST_DIR)/test_frost: gui/frost.h
$(HOST_TEST_DIR)/test_shadow9: gui/shadow9.h
HT_SRC_care_wallpaper := gui/care_wallpaper.c gui/livewall.c gui/scale.c
HT_SRC_font_roles := gui/font_roles.c
HT_SRC_ui_icons := gui/ui_icons.c
HT_SRC_ui_glyph := gui/ui_glyph_raster.c
$(HOST_TEST_DIR)/test_window_chrome: gui/window_chrome.h
$(HOST_TEST_DIR)/test_care_wallpaper: gui/care_wallpaper.h
$(HOST_TEST_DIR)/test_font_roles: gui/font_roles.h
$(HOST_TEST_DIR)/test_ui_icons: gui/ui_icons.h
$(HOST_TEST_DIR)/test_ui_glyph: gui/ui_glyph_raster.h gui/ui_glyph_data.h
$(HOST_TEST_DIR)/test_glass: gui/glass.h
$(HOST_TEST_DIR)/test_spring: gui/spring.h
$(HOST_TEST_DIR)/test_account_rules: kernel/account_rules.h

.SECONDEXPANSION:
$(HOST_TEST_DIR)/test_%: tests/host/test_%.c $$(HT_SRC_$$*) include/pure.h
	@mkdir -p $(HOST_TEST_DIR)
	gcc $(HOST_CFLAGS) -o $@ $< $(HT_SRC_$*) $(HOST_LIBS)


# -- CareHub / Timeline / Theme Studio (carehub-timeline-studio) --
HOST_TESTS    += timeline_core catalog theme_pkg kbd_layout
HOST_TESTS    += trust_codec
HT_SRC_trust_codec := kernel/trust_codec.c
$(HOST_TEST_DIR)/test_trust_codec: kernel/trust_codec.h
HOST_TESTS    += prefs_codec
HT_SRC_prefs_codec := gui/prefs_codec.c
$(HOST_TEST_DIR)/test_prefs_codec: gui/prefs_codec.h
HOST_TESTS    += draft_codec
HT_SRC_draft_codec := apps/draft_codec.c
$(HOST_TEST_DIR)/test_draft_codec: apps/draft_codec.h
HT_SRC_timeline_core := kernel/timeline_core.c
HT_SRC_catalog := apps/catalog.c apps/store_model.c
HT_SRC_theme_pkg := gui/theme_pkg.c apps/store_model.c
HT_SRC_kbd_layout := kernel/kbd_layout.c
$(HOST_TEST_DIR)/test_timeline_core: kernel/timeline_core.h
$(HOST_TEST_DIR)/test_catalog: apps/catalog.h apps/store_model.h
$(HOST_TEST_DIR)/test_theme_pkg: gui/theme_pkg.h apps/store_model.h
$(HOST_TEST_DIR)/test_kbd_layout: kernel/kbd_layout.h
# The update history names each kernel by its build stamp (__DATE__ __TIME__
# in kernel/trustlog.c), so that file is rebuilt on every make.
kernel/trustlog.o: .trust-force
.PHONY: .trust-force
.PHONY: host-test
host-test: $(addprefix $(HOST_TEST_DIR)/test_,$(HOST_TESTS))
	@set -e; for t in $^; do echo "  HOST  $$t"; ./$$t; done

clean:
	@rm -f $(ALL_OBJ) $(ALL_OBJ:.o=.d) kernel/kernel.elf careos.iso DOOM1.WAD.bin.o
	@rm -f tests/ring3_exit.o tests/ring3_exit tests/ring3_fault.o tests/ring3_fault tests/ring3_exit.bin.o
	@rm -f tests/ring3_isolate_a.o tests/ring3_isolate_a tests/ring3_isolate_a.bin.o
	@rm -f tests/ring3_isolate_b.o tests/ring3_isolate_b tests/ring3_isolate_b.bin.o
	@echo "  Cleaned (kept $(DISK) for persistent users/data)"

clean-all: clean reset-disk
	@echo "  Full clean complete"

help:
	@echo "  make              build disk + ISO"
	@echo "  make run          run in QEMU (multi-threaded TCG, SDL, PS/2 mouse)"
	@echo "  make run-1080p    run fullscreen (alias: run-fullscreen)"
	@echo "  make run-kvm      run with KVM acceleration (bare-metal Linux host)"
	@echo "  make run-whpx     run with WHPX acceleration (bare-metal Windows host)"
	@echo "  make run-nowindow headless serial-only"
	@echo "  make debug        run with GDB"
	@echo "  make clean        remove build artifacts (keeps disk/user data)"
	@echo "  make reset-disk   recreate blank disk image (wipes users/data)"
	@echo "  make clean-all    clean + reset disk"
	@echo ""
	@echo "  Mouse: click QEMU window to capture, Ctrl+Alt+G to release"
	@echo "  Fullscreen: Ctrl+Alt+F toggles it any time (or use make run-1080p)"
	@echo "  Display: override backend with make run QEMU_DISPLAY=gtk"

# Care SDK: build all examples against the SDK alone (see sdk/docs/).
.PHONY: sdk-test
sdk-test:
	$(MAKE) -C sdk sdk-test
