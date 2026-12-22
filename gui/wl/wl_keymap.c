/* CareOS gui/wl/wl_keymap.c -- the keymap programs get: a complete XKB text
 * for each CareOS layout (kernel/kbd_layout.h numbers). It needs no files on
 * the program's side. German has its umlauts, sharp s and AltGr characters
 * here, which the native console font lacks. */
#include "wl_core.h"

/* Four rows as "plain shift [altgr [altgr+shift]]" per key; see PLACES. */
static const char *const PLACES[] = {
    "TLDE", "AE01", "AE02", "AE03", "AE04", "AE05", "AE06", "AE07", "AE08", "AE09", "AE10", "AE11", "AE12",
    "AD01", "AD02", "AD03", "AD04", "AD05", "AD06", "AD07", "AD08", "AD09", "AD10", "AD11", "AD12", "BKSL",
    "AC01", "AC02", "AC03", "AC04", "AC05", "AC06", "AC07", "AC08", "AC09", "AC10", "AC11",
    "LSGT", "AB01", "AB02", "AB03", "AB04", "AB05", "AB06", "AB07", "AB08", "AB09", "AB10",
};
#define NPLACES (sizeof PLACES / sizeof PLACES[0])
/* A letter alone means "a A"; keys are separated by commas. */
static const char *const LAYOUT[4] = {
    "grave asciitilde,1 exclam,2 at,3 numbersign,4 dollar,5 percent,6 asciicircum,7 ampersand,8 asterisk,9 parenleft,0 parenright,minus underscore,equal plus,"
    "q,w,e,r,t,y,u,i,o,p,bracketleft braceleft,bracketright braceright,backslash bar,a,s,d,f,g,h,j,k,l,semicolon colon,apostrophe quotedbl,"
    "less greater,z,x,c,v,b,n,m,comma less,period greater,slash question",
    "grave notsign bar,1 exclam,2 quotedbl,3 sterling,4 dollar EuroSign,5 percent,6 asciicircum,7 ampersand,8 asterisk,9 parenleft,0 parenright,minus underscore,equal plus,"
    "q,w,e E eacute Eacute,r,t,y,u U uacute Uacute,i I iacute Iacute,o O oacute Oacute,p,bracketleft braceleft,bracketright braceright,numbersign asciitilde,a A aacute Aacute,s,d,f,g,h,j,k,l,semicolon colon,apostrophe at,"
    "backslash bar,z,x,c,v,b,n,m,comma less,period greater,slash question",
    "asciicircum degree,1 exclam,2 quotedbl twosuperior,3 section threesuperior,4 dollar,5 percent,6 ampersand,7 slash braceleft,8 parenleft bracketleft,9 parenright bracketright,0 equal braceright,ssharp question backslash,acute grave,"
    "q Q at,w,e E EuroSign,r,t,z,u,i,o,p,udiaeresis Udiaeresis,plus asterisk asciitilde,numbersign apostrophe,a,s,d,f,g,h,j,k,l,odiaeresis Odiaeresis,adiaeresis Adiaeresis,"
    "less greater bar,y,x,c,v,b,n,m M mu,comma semicolon,period colon,minus underscore",
    "grave asciitilde,1 exclam,2 at,3 numbersign,4 dollar,5 percent,6 asciicircum,7 ampersand,8 asterisk,9 parenleft,0 parenright,bracketleft braceleft,bracketright braceright,"
    "apostrophe quotedbl,comma less,period greater,p,y,f,g,c,r,l,slash question,equal plus,backslash bar,a,o,e,u,i,d,h,t,n,s,minus underscore,"
    "less greater,semicolon colon,q,j,k,x,b,m,w,v,z",
};
static const struct { const char *place; u8 code; const char *sym; } FIXED[] = {      /* code: evdev */
    {"ESC",1,"Escape"},{"BKSP",14,"BackSpace"},{"TAB",15,"Tab, ISO_Left_Tab"},{"RTRN",28,"Return"},{"LCTL",29,"Control_L"},{"LFSH",42,"Shift_L"},{"RTSH",54,"Shift_R"},
    {"LALT",56,"Alt_L"},{"SPCE",57,"space"},{"CAPS",58,"Caps_Lock"},{"NMLK",69,"Num_Lock"},{"SCLK",70,"Scroll_Lock"},{"RCTL",97,"Control_R"},{"PRSC",99,"Print"},
    {"FK01",59,"F1"},{"FK02",60,"F2"},{"FK03",61,"F3"},{"FK04",62,"F4"},{"FK05",63,"F5"},{"FK06",64,"F6"},{"FK07",65,"F7"},{"FK08",66,"F8"},{"FK09",67,"F9"},{"FK10",68,"F10"},{"FK11",87,"F11"},{"FK12",88,"F12"},
    {"KPMU",55,"KP_Multiply"},{"KPSU",74,"KP_Subtract"},{"KPAD",78,"KP_Add"},{"KPEN",96,"KP_Enter"},{"KPDV",98,"KP_Divide"},
    {"KP7",71,"KP_Home, KP_7"},{"KP8",72,"KP_Up, KP_8"},{"KP9",73,"KP_Prior, KP_9"},{"KP4",75,"KP_Left, KP_4"},{"KP5",76,"KP_Begin, KP_5"},{"KP6",77,"KP_Right, KP_6"},{"KP1",79,"KP_End, KP_1"},{"KP2",80,"KP_Down, KP_2"},{"KP3",81,"KP_Next, KP_3"},{"KP0",82,"KP_Insert, KP_0"},{"KPDL",83,"KP_Delete, KP_Decimal"},
    {"HOME",102,"Home"},{"UP",103,"Up"},{"PGUP",104,"Prior"},{"LEFT",105,"Left"},{"RGHT",106,"Right"},{"END",107,"End"},{"DOWN",108,"Down"},{"PGDN",109,"Next"},{"INS",110,"Insert"},{"DELE",111,"Delete"},
    {"MUTE",113,"XF86AudioMute"},{"VOL-",114,"XF86AudioLowerVolume"},{"VOL+",115,"XF86AudioRaiseVolume"},{"PAUS",119,"Pause"},{"LWIN",125,"Super_L"},{"RWIN",126,"Super_R"},{"COMP",127,"Menu"},
};
#define NFIXED (sizeof FIXED / sizeof FIXED[0])
static u8 place_code(u32 i) {
    return (u8)(i == 0 ? 41 : i < 13 ? 1 + i : i < 25 ? 3 + i : i == 25 ? 43 : i < 37 ? 4 + i : i == 37 ? 86 : 6 + i);
}
static const char TYPES[] =
    "};\nxkb_types \"careos\" {\nvirtual_modifiers NumLock,LevelThree,Alt,Super;\n"
    "type \"ONE_LEVEL\" { modifiers= none; level_name[Level1]= \"Any\"; };\n"
    "type \"TWO_LEVEL\" { modifiers= Shift; map[Shift]= Level2; level_name[Level1]= \"Base\"; level_name[Level2]= \"Shift\"; };\n"
    "type \"ALPHABETIC\" { modifiers= Shift+Lock; map[Shift]= Level2; map[Lock]= Level2; level_name[Level1]= \"Base\"; level_name[Level2]= \"Caps\"; };\n"
    "type \"KEYPAD\" { modifiers= Shift+NumLock; map[NumLock]= Level2; level_name[Level1]= \"Base\"; level_name[Level2]= \"Number\"; };\n"
    "type \"FOUR_LEVEL\" { modifiers= Shift+LevelThree; map[Shift]= Level2; map[LevelThree]= Level3; map[Shift+LevelThree]= Level4; level_name[Level1]= \"Base\"; level_name[Level2]= \"Shift\"; level_name[Level3]= \"AltGr\"; level_name[Level4]= \"Shift AltGr\"; };\n"
    "type \"FOUR_LEVEL_ALPHABETIC\" { modifiers= Shift+Lock+LevelThree; map[Shift]= Level2; map[Lock]= Level2; map[LevelThree]= Level3; map[Shift+LevelThree]= Level4; map[Lock+LevelThree]= Level4; map[Shift+Lock+LevelThree]= Level3; level_name[Level1]= \"Base\"; level_name[Level2]= \"Shift\"; level_name[Level3]= \"AltGr\"; level_name[Level4]= \"Shift AltGr\"; };\n"
    "};\nxkb_compatibility \"careos\" {\nvirtual_modifiers NumLock,LevelThree,Alt,Super;\ninterpret.useModMapMods= AnyLevel;\ninterpret.repeat= False;\n"
    "interpret ISO_Level3_Shift+AnyOf(all) { virtualModifier= LevelThree; action= SetMods(modifiers=LevelThree,clearLocks); };\n"
    "interpret Alt_L+AnyOf(all) { virtualModifier= Alt; action= SetMods(modifiers=modMapMods,clearLocks); };\n"
    "interpret Alt_R+AnyOf(all) { virtualModifier= Alt; action= SetMods(modifiers=modMapMods,clearLocks); };\n"
    "interpret Super_L+AnyOf(all) { virtualModifier= Super; action= SetMods(modifiers=modMapMods,clearLocks); };\n"
    "interpret Super_R+AnyOf(all) { virtualModifier= Super; action= SetMods(modifiers=modMapMods,clearLocks); };\n"
    "interpret Num_Lock+AnyOf(all) { virtualModifier= NumLock; action= LockMods(modifiers=NumLock); };\n"
    "interpret Caps_Lock+AnyOfOrNone(all) { action= LockMods(modifiers=Lock); };\n"
    "interpret Any+AnyOf(all) { action= SetMods(modifiers=modMapMods,clearLocks); };\n"
    "indicator \"Caps Lock\" { whichModState= locked; modifiers= Lock; };\nindicator \"Num Lock\" { whichModState= locked; modifiers= NumLock; };\n"
    "};\nxkb_symbols \"careos\" {\n";

static u32 put(char *b, u32 n, const char *s) { u32 l = (u32)kstrlen(s); if (b) kmemcpy(b + n, s, l); return n + l; }
static u32 num(char *b, u32 n, u32 v) { char t[4]; u32 k = 0; do t[k++] = (char)('0' + v % 10); while (v /= 10); while (k) { char c[2] = { t[--k], 0 }; n = put(b, n, c); } return n; }
static u32 build(char *b, u32 layout) {
    u32 n = put(b, 0, "xkb_keymap {\nxkb_keycodes \"careos\" {\nminimum = 8;\nmaximum = 255;\n");
    for (u32 i = 0; i < NPLACES + NFIXED + 1; i++) {
        n = put(b, n, "<"); n = put(b, n, i < NPLACES ? PLACES[i] : i < NPLACES + NFIXED ? FIXED[i - NPLACES].place : "RALT");
        n = put(b, n, "> = "); n = num(b, n, 8u + (i < NPLACES ? place_code(i) : i < NPLACES + NFIXED ? FIXED[i - NPLACES].code : 100)); n = put(b, n, ";\n");
    }
    n = put(b, n, "indicator 1 = \"Caps Lock\";\nindicator 2 = \"Num Lock\";\n");
    n = put(b, n, TYPES);
    n = put(b, n, "name[group1]=\""); n = put(b, n, layout == 1 ? "English (UK)" : layout == 2 ? "German" : layout == 3 ? "English (Dvorak)" : "English (US)"); n = put(b, n, "\";\n");
    const char *s = LAYOUT[layout];
    for (u32 i = 0; i < NPLACES; i++) {
        char sym[4][24]; u32 k = 0, l = 0;
        kmemset(sym, 0, sizeof sym);
        for (; *s && *s != ','; s++) { if (*s == ' ') { k++; l = 0; } else sym[k][l++] = *s; }
        if (*s) s++;
        bool letter = !sym[0][1] && sym[0][0] >= 'a' && sym[0][0] <= 'z';
        if (!k && letter) { sym[1][0] = (char)(sym[0][0] - 32); k = 1; }
        bool alpha = letter || (layout == 2 && (i == 23 || i == 35 || i == 36));       /* umlauts follow caps lock too */
        n = put(b, n, "key <"); n = put(b, n, PLACES[i]); n = put(b, n, "> { type= \"");
        n = put(b, n, k < 2 ? (alpha ? "ALPHABETIC" : "TWO_LEVEL") : alpha ? "FOUR_LEVEL_ALPHABETIC" : "FOUR_LEVEL"); n = put(b, n, "\", symbols[Group1]= [ ");
        for (u32 j = 0; j < (k < 2 ? 2u : 4u); j++) { if (j) n = put(b, n, ", "); n = put(b, n, sym[j][0] ? sym[j] : "NoSymbol"); }
        n = put(b, n, " ] };\n");
    }
    for (u32 i = 0; i < NFIXED; i++) {
        bool two = false, pad = FIXED[i].place[0] == 'K' && FIXED[i].place[1] == 'P';
        for (const char *c = FIXED[i].sym; *c; c++) two |= *c == ',';
        n = put(b, n, "key <"); n = put(b, n, FIXED[i].place); n = put(b, n, "> { type= \""); n = put(b, n, !two ? "ONE_LEVEL" : pad ? "KEYPAD" : "TWO_LEVEL");
        n = put(b, n, "\", symbols[Group1]= [ "); n = put(b, n, FIXED[i].sym); n = put(b, n, " ] };\n");
    }
    bool gr = layout == 1 || layout == 2;
    n = put(b, n, gr ? "key <RALT> { type= \"ONE_LEVEL\", symbols[Group1]= [ ISO_Level3_Shift ] };\nmodifier_map Mod5 { <RALT> };\n" : "key <RALT> { type= \"ONE_LEVEL\", symbols[Group1]= [ Alt_R ] };\nmodifier_map Mod1 { <RALT> };\n");
    return put(b, n, "modifier_map Shift { <LFSH>, <RTSH> };\nmodifier_map Lock { <CAPS> };\nmodifier_map Control { <LCTL>, <RCTL> };\nmodifier_map Mod1 { <LALT> };\nmodifier_map Mod2 { <NMLK> };\nmodifier_map Mod4 { <LWIN>, <RWIN> };\n};\n};\n");
}
const char *wl_keymap_text(u32 layout, u32 *len) {
    static char *s_text; static u32 s_for = ~0u, s_len;
    if (layout > 3) layout = 0;
    if (!s_text || s_for != layout) {
        if (s_text) kfree(s_text);
        s_len = build(0, layout) + 1;
        if (!(s_text = (char *)kmalloc(s_len))) { *len = 1; s_for = ~0u; return ""; }
        s_text[build(s_text, layout)] = 0; s_for = layout;
    }
    *len = s_len;
    return s_text;
}
