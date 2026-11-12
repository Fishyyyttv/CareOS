/* apps/audio_dec.h -- audio files in memory to 16-bit PCM (apps/audio_dec.c). */
#ifndef CAREOS_AUDIO_DEC_H
#define CAREOS_AUDIO_DEC_H

#define ADEC_WAV  1
#define ADEC_FLAC 2
#define ADEC_MP3  3
#define ADEC_MAX_CH 8

typedef struct {
    const u8 *d;                /* the whole file; the caller keeps it alive */
    u32 n, pos;                 /* its length; where the next frame / sample starts */
    int kind;                   /* ADEC_* */
    u32 rate, ch;               /* sample rate; channels in the file */
    u32 out_ch;                 /* channels delivered: 1 or 2 (more are folded to the first two) */
    u32 bits;                   /* bits per sample in the file */
    u64 total;                  /* frames in the file, 0 if unknown */
    u64 done;                   /* frames delivered so far */
    /* WAV */
    u32 wav_end, wav_fmt, wav_bytes;
    /* FLAC */
    u32 max_block;
    i32 *buf[2];                /* decoded block, first two channels */
    i32 *scratch;               /* the other channels are decoded here and dropped */
    u32 blk_len, blk_at;
    /* MP3 (web/third_party/minimp3) */
    void *mp3;                  /* mp3dec_t */
    i16 *mp3_pcm;               /* one decoded frame, interleaved */
    u32 mp3_ch;                 /* channels in that frame */
} adec_t;

/* What the file is, from its first bytes: a short name ("WAV", "MP3", ...) or NULL. */
const char *adec_sniff(const u8 *d, u32 n);

/* Start decoding. False with *why set when the format is not one CareOS can
 * play, or the file is damaged. */
bool adec_open(adec_t *a, const u8 *d, u32 n, const char **why);

/* Up to max_frames frames of interleaved 16-bit samples (out_ch per frame) into
 * out. Returns the frames written; 0 at the end of the file or on damage. */
u32  adec_read(adec_t *a, i16 *out, u32 max_frames);

void adec_close(adec_t *a);

#endif
