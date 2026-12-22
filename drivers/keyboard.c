/* =============================================================================
 * CareOS - drivers/keyboard.c
 * PS/2 keyboard driver — full scancode set 1 translation
 * ============================================================================= */
#include "kernel.h"
#include "usb.h"
#include "../kernel/kbd_layout.h"
#include "keyraw.h"

static u32 kb_layout = 0;   /* kbl_id_t; US unless the user picked another */
void keyboard_set_layout(u32 l) { kb_layout = l < KBL_COUNT ? l : 0; }
u32  keyboard_get_layout(void) { return kb_layout; }

/* Circular key buffer */
static char kb_buf[KB_BUF_SIZE];
static u32  kb_head = 0;
static u32  kb_tail = 0;
static bool shift_down   = false;
/* What was held when each key went down. The desktop reads its keys once a frame,
 * and by then a quick Ctrl+Right has let go of Ctrl: while it works on a key,
 * "held" also means held with that key. */
static u8   kb_mods[KB_BUF_SIZE];
static u8   key_mods;
void keyboard_with_key(void)  { key_mods = kb_head != kb_tail ? kb_mods[kb_tail] : 0; }
void keyboard_keys_done(void) { key_mods = 0; }
static bool ctrl_down    = false;
static bool alt_down     = false;
static bool caps_lock    = false;
/* Super/Meta ("Windows") key. Arrives as the extended sequence 0xE0 0x5B (left)
 * / 0x5C (right); the driver ignored 0xE0 entirely before, so these -- and the
 * arrow keys -- were undecoded. A lone press-and-release with no other key in
 * between latches a "tap", which the desktop reads to summon the launcher. */
static bool super_down   = false;
static bool super_used   = false;   /* another key was pressed during the hold */
static bool e0_prefix    = false;   /* previous byte was the 0xE0 extend marker */
static volatile bool super_tap_latch = false;
/* Physical up/down state of every key, indexed by set-1 make code with 0x80
 * added for E0-extended keys (so Up arrow is 0xC8). Games poll this to get
 * real key releases; the char queue only ever reports presses. */
static volatile bool key_held[256];

/* US QWERTY scancode-to-ASCII (unshifted) */
static const char sc_normal[128] = {
    0,  27, '1','2','3','4','5','6','7','8','9','0','-','=','\b',
    '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
    0,  'a','s','d','f','g','h','j','k','l',';','\'','`',
    0,  '\\','z','x','c','v','b','n','m',',','.','/', 0,
    '*', 0, ' ', 0,
    0,0,0,0,0,0,0,0,0,0,  /* F1-F10 */
    0,0,                   /* NumLock, ScrollLock */
    '7','8','9','-','4','5','6','+','1','2','3','0','.', /* keypad */
    0,0,0,
    0,0                    /* F11,F12 */
};

/* Shifted versions */
static const char sc_shifted[128] = {
    0,  27, '!','@','#','$','%','^','&','*','(',')','_','+','\b',
    '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',
    0,  'A','S','D','F','G','H','J','K','L',':','"','~',
    0,  '|','Z','X','C','V','B','N','M','<','>','?', 0,
    '*', 0, ' ', 0,
    0,0,0,0,0,0,0,0,0,0,
    0,0,
    '7','8','9','-','4','5','6','+','1','2','3','0','.', 0,0,0,0,0
};

void kb_push_char(char c) {
    u32 next = (kb_head + 1) % KB_BUF_SIZE;
    if (next != kb_tail) {
        kb_buf[kb_head] = c; kb_mods[kb_head] = (u8)((ctrl_down ? 1 : 0) | (alt_down ? 2 : 0) | (shift_down ? 4 : 0) | (super_down ? 8 : 0));
        kb_head = next;
        keyraw_char();
    }
}

/* Feed one set-1 scancode byte. Used by the PS/2 IRQ and by the USB HID
 * keyboard (drivers/usb) so both share one decoder, modifier state, layout
 * translation and queue. */
void keyboard_feed_scancode(u8 sc) {

    /* Extended-key marker: the real key code is in the next byte. */
    if (sc == 0xE0) { e0_prefix = true; return; }

    bool released = (sc & 0x80) != 0;
    u8   key      = sc & 0x7F;
    keyraw_key((u8)(key | (e0_prefix ? 0x80 : 0)), !released, !released && key_held[key | (e0_prefix ? 0x80 : 0)]);
    key_held[key | (e0_prefix ? 0x80 : 0)] = !released;

    if (e0_prefix) {
        e0_prefix = false;
        if (key == 0x5B || key == 0x5C) {          /* left / right Super */
            if (!released) { super_down = true; super_used = false; }
            else { if (super_down && !super_used) super_tap_latch = true; super_down = false; }
            return;
        }
        /* Any other extended key (arrows, etc.) counts as "used" so it cannot be
         * mistaken for a bare Super tap. */
        if (super_down && !released) super_used = true;
        if (key == 0x1D) { ctrl_down = !released; return; }   /* right Ctrl */
        if (key == 0x38) { alt_down  = !released; return; }   /* right Alt  */
        if (released) return;
        /* Navigation keys become ANSI/xterm escape sequences, which the text
         * shell already parses; the GUI collapses them to single KEY_* codes
         * (see gui_read_key()). Home/End use ESC[H / ESC[F rather than
         * Ctrl+A/Ctrl+E so they stay distinguishable from real chords. */
        char seq = 0;
        switch (key) {
        case 0x48: seq = 'A'; break;   /* Up    */
        case 0x50: seq = 'B'; break;   /* Down  */
        case 0x4D: seq = 'C'; break;   /* Right */
        case 0x4B: seq = 'D'; break;   /* Left  */
        case 0x47: seq = 'H'; break;   /* Home  */
        case 0x4F: seq = 'F'; break;   /* End   */
        case 0x53: kb_push_char(0x7F); return;   /* Delete */
        case 0x49: kb_push_char(0x1B); kb_push_char('['); kb_push_char('5'); kb_push_char('~'); return; /* PgUp */
        case 0x51: kb_push_char(0x1B); kb_push_char('['); kb_push_char('6'); kb_push_char('~'); return; /* PgDn */
        case 0x1C: kb_push_char('\n'); return;   /* keypad Enter */
        case 0x35: kb_push_char('/');  return;   /* keypad '/'  */
        default: return;
        }
        kb_push_char(0x1B); kb_push_char('['); kb_push_char(seq);
        return;
    }

    /* Any ordinary key pressed while Super is held cancels the tap-to-open. */
    if (!released && super_down) super_used = true;

    /* Track modifiers */
    if (key == 0x2A || key == 0x36) { shift_down = !released; return; }
    if (key == 0x1D) { ctrl_down  = !released; return; }
    if (key == 0x38) { alt_down   = !released; return; }
    if (key == 0x3A && !released) { caps_lock = !caps_lock; return; }

    if (released) return;

    if (key < 128) {
        bool use_upper = shift_down ^ caps_lock;
        char c = use_upper ? sc_shifted[key] : sc_normal[key];
        if (kb_layout) c = kbl_translate(kb_layout, (u8)key, use_upper, c);
        if (ctrl_down && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
            char lc = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
            kb_push_char(lc & 0x1F);
            return;
        }
        if (c) kb_push_char(c);
    }
}

static void keyboard_irq(registers_t *r) {
    (void)r;
    keyboard_feed_scancode(inb(KB_DATA_PORT));
}

void keyboard_init(void) {
    /* Flush any pending data */
    while (inb(KB_STATUS_PORT) & 1) inb(KB_DATA_PORT);
    register_interrupt_handler(IRQ0 + 1, keyboard_irq);
}

bool keyboard_haschar(void) { return kb_head != kb_tail; }

char keyboard_getchar(void) {
    while (!keyboard_haschar()) __asm__ volatile ("hlt");
    char c = kb_buf[kb_tail];
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    kb_tail = (kb_tail + 1) % KB_BUF_SIZE; keyraw_read();
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return c;
}

/* Next buffered char without consuming it, or 0 when the buffer is empty. */
char keyboard_peekchar(void) {
    return keyboard_haschar() ? kb_buf[kb_tail] : 0;
}

void keyboard_flush(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    kb_head = kb_tail = 0; keyraw_flush();
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}
bool keyboard_caps_on(void) { return caps_lock; }


bool keyboard_ctrl_held(void) { return ctrl_down || (key_mods & 1); }
bool keyboard_alt_held(void) { return alt_down || (key_mods & 2); }
bool keyboard_shift_held(void) { return shift_down || (key_mods & 4); }
bool keyboard_super_held(void) { return super_down || (key_mods & 8); }
/* The pointer did something with Super held: letting go is not a tap. */
void keyboard_super_use(void) { super_used = true; }
bool keyboard_key_held(u8 code) { return key_held[code]; }

/* One-shot: true once after a lone Super tap, then clears. */
bool keyboard_super_tapped(void) {
    bool v = super_tap_latch;
    super_tap_latch = false;
    return v;
}

