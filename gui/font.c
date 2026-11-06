/* CareOS gui/font.c -- active font family and registry. */
#include "kernel.h"
#include "font.h"
#include "gui.h"

extern const font_family_t font_jetbrains_mono;
extern const font_family_t font_jetbrains_mono_bold;
extern const font_family_t font_classic;
extern const font_family_t font_ibm_plex_mono;
extern const font_family_t font_ibm_plex_mono_bold;
extern const font_family_t font_ibm_plex_sans;        /* proportional */
extern const font_family_t font_ibm_plex_sans_bold;

static const font_family_t *registry[] = {
    &font_jetbrains_mono,
    &font_jetbrains_mono_bold,
    &font_classic,
    &font_ibm_plex_mono,
    &font_ibm_plex_mono_bold,
    &font_ibm_plex_sans,
    &font_ibm_plex_sans_bold,
};
#define REGISTRY_COUNT (sizeof(registry) / sizeof(registry[0]))

static u32 active_index = 0;

u32 font_registry_count(void) { return (u32)REGISTRY_COUNT; }
u32 font_active_index(void)   { return active_index; }

const char *font_registry_name(u32 index) {
    if (index >= REGISTRY_COUNT) return "";
    return registry[index]->name;
}

const font_face_t *font_face_at(u32 size_index) {
    if (size_index >= FONT_FACES) size_index = FONT_BODY;
    return &registry[active_index]->faces[size_index];
}

/* Bold resolves to the Bold family that matches the active choice, so
 * gfx_str_bold() renders real weight rather than a synthetic one. IBM Plex Mono
 * pairs with its own bold; everything else falls back to JetBrains Mono Bold. */
const font_face_t *font_bold_face_at(u32 size_index) {
    if (size_index >= FONT_FACES) size_index = FONT_BODY;
    const font_family_t *bold = &font_jetbrains_mono_bold;
    if (registry[active_index] == &font_ibm_plex_mono ||
        registry[active_index] == &font_ibm_plex_mono_bold)
        bold = &font_ibm_plex_mono_bold;
    else if (registry[active_index] == &font_ibm_plex_sans ||
             registry[active_index] == &font_ibm_plex_sans_bold)
        bold = &font_ibm_plex_sans_bold;
    return &bold->faces[size_index];
}

void font_set_family(u32 index) {
    if (index >= REGISTRY_COUNT) return;
    active_index = index;
    const font_face_t *body = &registry[active_index]->faces[FONT_BODY];
    GFX_FONT_W = body->advance;
    GFX_FONT_H = body->line_h;
}

void font_init(void) {
    const careos_settings_t *s = settings_get();
    font_set_family(s->font_family < REGISTRY_COUNT ? s->font_family : 0u);
}

/* Typefaces offered in Settings and onboarding, in display order. Each maps to
 * a registry index; the Bold registry variants are reached through the weight
 * of the family, so they are not listed separately. */
static const struct { u8 reg; const char *label; } CHOICES[] = {
    { 0, "Figtree" }, { 5, "Plex Sans" }, { 3, "Plex Mono" }, { 1, "JetBrains" }, { 2, "Pixel" },
};
#define CHOICE_COUNT ((u32)(sizeof(CHOICES) / sizeof(CHOICES[0])))

u32 font_choice_count(void) { return CHOICE_COUNT; }
const char *font_choice_label(u32 pos) { return pos < CHOICE_COUNT ? CHOICES[pos].label : ""; }
u32 font_choice_reg(u32 pos) { return pos < CHOICE_COUNT ? CHOICES[pos].reg : 0u; }
u32 font_choice_pos(u32 reg) {
    if (reg == 4) reg = 3;
    if (reg == 6) reg = 5;
    for (u32 i = 0; i < CHOICE_COUNT; i++) if (CHOICES[i].reg == reg) return i;
    return 0;
}
