/* =============================================================================
 * CareOS - apps/audio_cmds.c
 * Terminal commands for audio:  play <file.wav> | volume | audio
 * (WAV player = `play`; decoding/streaming lives in kernel/audio.c.)
 * Returns true when argv[0] was one of ours; text goes to `out`.
 * ============================================================================= */
#include "kernel.h"
#include "audio_mixer.h"

static void cat(char *out, u32 cap, const char *s) {
    u32 n = (u32)kstrlen(out);
    while (*s && n + 1 < cap) out[n++] = *s++;
    out[n] = 0;
}
static void cat_u(char *out, u32 cap, u32 v) { char b[12]; kutoa(v, b, 10); cat(out, cap, b); }

static bool parse_pct(const char *s, int *v) {
    if (!*s) return false;
    int n = 0;
    for (; *s; s++) { if (*s < '0' || *s > '9') return false; n = n * 10 + (*s - '0'); if (n > 1000) break; }
    *v = n > 100 ? 100 : n;
    return true;
}

static void status(char *out, u32 cap) {
    cat(out, cap, "device: "); cat(out, cap, audio_backend_name());
    cat(out, cap, "\nmaster: "); cat_u(out, cap, audio_master_get()); cat(out, cap, "%");
    if (audio_master_muted()) cat(out, cap, " (muted)");
    cat(out, cap, "\nstreams:\n");
    int shown = 0;
    for (u32 i = 0; i < audio_stream_count(); i++) {
        audio_stream_info_t s;
        if (!audio_stream_info(i, &s) || !s.active) continue;
        cat(out, cap, "  #"); cat_u(out, cap, s.id); cat(out, cap, " "); cat(out, cap, s.name);
        cat(out, cap, "  vol "); cat_u(out, cap, s.volume); cat(out, cap, "%  ");
        cat_u(out, cap, s.rate); cat(out, cap, "Hz ch"); cat_u(out, cap, s.channels);
        cat(out, cap, " "); cat_u(out, cap, s.bits); cat(out, cap, "bit\n");
        shown++;
    }
    if (!shown) cat(out, cap, "  (none playing)\n");
}

bool audio_term_cmd(int argc, char **argv, fs_node_t *cwd, char *out, u32 cap) {
    if (argc < 1) return false;
    out[0] = 0;
    const char *c = argv[0];

    if (!kstrcmp(c, "play")) {
        if (argc < 2) { cat(out, cap, "usage: play <file.wav>  (also: play --chime | --notify | --error | --shot | --tick | --battery)\n"); return true; }
        if (!kstrcmp(argv[1], "--chime"))   { audio_sound(SND_STARTUP); return true; }
        if (!kstrcmp(argv[1], "--notify"))  { audio_sound(SND_NOTIFY);  return true; }
        if (!kstrcmp(argv[1], "--error"))   { audio_sound(SND_ERROR);   return true; }
        if (!kstrcmp(argv[1], "--shot"))    { audio_sound(SND_SCREENSHOT); return true; }
        if (!kstrcmp(argv[1], "--tick"))    { audio_sound(SND_TICK); return true; }
        if (!kstrcmp(argv[1], "--battery")) { audio_sound(SND_LOW_BATTERY); return true; }
        if (!audio_available()) { cat(out, cap, "play: no audio device (try QEMU -device intel-hda -device hda-output)\n"); return true; }
        fs_node_t *f = argv[1][0] == '/' ? vfs_resolve_path(argv[1]) : vfs_find(cwd, argv[1]);
        if (!f || f->type != FS_FILE) { cat(out, cap, "play: file not found\n"); return true; }
        char path[FS_PATH_MAX]; vfs_get_path(f, path, sizeof path);
        int id = audio_play_wav_file(path);
        if (id == -22) cat(out, cap, "play: not a 16/8-bit PCM WAV\n");
        else if (id < 0) { cat(out, cap, "play: failed ("); cat_u(out, cap, (u32)-id); cat(out, cap, ")\n"); }
        else { cat(out, cap, "playing "); cat(out, cap, f->name); cat(out, cap, " (stream #"); cat_u(out, cap, (u32)id); cat(out, cap, ")\n"); }
        return true;
    }
    if (!kstrcmp(c, "volume")) {
        int v;
        if (argc < 2) { cat(out, cap, "master volume: "); cat_u(out, cap, audio_master_get()); cat(out, cap, "%\n"); }
        else if (!kstrcmp(argv[1], "mute"))   { audio_master_set_muted(true);  cat(out, cap, "muted\n"); }
        else if (!kstrcmp(argv[1], "unmute")) { audio_master_set_muted(false); cat(out, cap, "unmuted\n"); }
        else if (parse_pct(argv[1], &v)) { audio_master_set((u8)v); audio_master_set_muted(false); audio_sound(SND_TICK); cat(out, cap, "master volume: "); cat_u(out, cap, (u32)v); cat(out, cap, "%\n"); }
        else cat(out, cap, "usage: volume [0-100|mute|unmute]\n");
        return true;
    }
    if (!kstrcmp(c, "audio")) {
        if (argc >= 3 && !kstrcmp(argv[1], "stream")) {       /* audio stream <id> <0-100> */
            int v; u32 id = (u32)katoi(argv[2]);
            if (argc >= 4 && parse_pct(argv[3], &v) && audio_stream_set_volume(id, (u8)v) == 0) cat(out, cap, "ok\n");
            else cat(out, cap, "usage: audio stream <id> <0-100>\n");
        } else if (argc >= 2 && !kstrcmp(argv[1], "stop")) {
            for (u32 i = 0; i < audio_stream_count(); i++) audio_stream_close(i, false);
            cat(out, cap, "stopped all streams\n");
        } else status(out, cap);
        return true;
    }
    return false;
}
