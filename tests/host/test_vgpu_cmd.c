/* tests/host/test_vgpu_cmd.c -- VirtIO-GPU 2D command encoding (byte layout per the
 * VirtIO 1.1 spec, section 5.7.6), clamping, and display-info parsing. */
#include "pure.h"
#include "vgpu_cmd.h"
#include <assert.h>
#include <string.h>

static u8 b[512];
static u32 le32(u32 off) { return (u32)b[off] | (u32)b[off+1] << 8 | (u32)b[off+2] << 16 | (u32)b[off+3] << 24; }
static u64 le64(u32 off) { return (u64)le32(off) | (u64)le32(off + 4) << 32; }
static void fresh(void) { memset(b, 0xAA, sizeof b); }

/* Every request starts with the 24-byte control header: type, flags, fence, ctx, ring. */
static void header_is_clean(u32 type) {
    assert(le32(0) == type);
    for (u32 i = 4; i < 24; i++) assert(b[i] == 0);
}

static void test_display_info(void) {
    fresh();
    assert(vgpu_display_info(b) == 24);
    header_is_clean(VGPU_CMD_GET_DISPLAY_INFO);
}
static void test_create_2d(void) {
    fresh();
    assert(vgpu_create_2d(b, 7, VGPU_FORMAT_B8G8R8X8, 1920, 1080) == 40);
    header_is_clean(VGPU_CMD_RESOURCE_CREATE_2D);
    assert(le32(24) == 7 && le32(28) == VGPU_FORMAT_B8G8R8X8 && le32(32) == 1920 && le32(36) == 1080);
    assert(VGPU_FORMAT_B8G8R8X8 == 2);          /* 0x00RRGGBB little-endian: bytes B, G, R, X */
}
static void test_attach_backing_one_entry(void) {
    fresh();
    assert(vgpu_attach_backing(b, 7, 0x12345000ull, 1920u * 1080u * 4u) == 48);
    header_is_clean(VGPU_CMD_RESOURCE_ATTACH_BACKING);
    assert(le32(24) == 7 && le32(28) == 1);                     /* resource, nr_entries */
    assert(le64(32) == 0x12345000ull && le32(40) == 1920u * 1080u * 4u && le32(44) == 0);
}
static void test_set_scanout(void) {
    fresh();
    assert(vgpu_set_scanout(b, 0, 7, 1920, 1080) == 48);
    header_is_clean(VGPU_CMD_SET_SCANOUT);
    assert(le32(24) == 0 && le32(28) == 0 && le32(32) == 1920 && le32(36) == 1080);   /* rect */
    assert(le32(40) == 0 && le32(44) == 7);                     /* scanout id, resource id */
}
static void test_transfer_offset_is_the_rect_corner(void) {
    fresh();
    assert(vgpu_transfer_2d(b, 7, 10, 20, 30, 40, 1920, 1080) == 56);
    header_is_clean(VGPU_CMD_TRANSFER_TO_HOST_2D);
    assert(le32(24) == 10 && le32(28) == 20 && le32(32) == 30 && le32(36) == 40);
    assert(le64(40) == 20ull * 1920 * 4 + 10ull * 4);           /* byte offset of (10,20) in the backing */
    assert(le32(48) == 7 && le32(52) == 0);
}
static void test_flush(void) {
    fresh();
    assert(vgpu_flush(b, 7, 0, 0, 1920, 1080, 1920, 1080) == 48);
    header_is_clean(VGPU_CMD_RESOURCE_FLUSH);
    assert(le32(24) == 0 && le32(32) == 1920 && le32(36) == 1080 && le32(40) == 7 && le32(44) == 0);
}
static void test_rects_are_clamped(void) {
    fresh();
    assert(vgpu_transfer_2d(b, 7, -5, -6, 20, 20, 100, 100) == 56);
    assert(le32(24) == 0 && le32(28) == 0 && le32(32) == 15 && le32(36) == 14 && le64(40) == 0);
    fresh();
    assert(vgpu_flush(b, 7, 90, 95, 50, 50, 100, 100) == 48);
    assert(le32(24) == 90 && le32(28) == 95 && le32(32) == 10 && le32(36) == 5);
}
static void test_nothing_left_emits_nothing(void) {
    fresh();
    assert(vgpu_transfer_2d(b, 7, 100, 0, 10, 10, 100, 100) == 0);
    assert(vgpu_transfer_2d(b, 7, -30, 0, 10, 10, 100, 100) == 0);
    assert(vgpu_flush(b, 7, 5, 5, 0, 10, 100, 100) == 0);
    assert(vgpu_flush(b, 7, 5, 5, 10, -1, 100, 100) == 0);
    assert(b[0] == 0xAA);                                       /* untouched */
}
static void test_unref_and_detach(void) {
    fresh();
    assert(vgpu_detach_backing(b, 7) == 32);
    header_is_clean(VGPU_CMD_RESOURCE_DETACH_BACKING);
    assert(le32(24) == 7 && le32(28) == 0);
    fresh();
    assert(vgpu_unref(b, 7) == 32);
    header_is_clean(VGPU_CMD_RESOURCE_UNREF);
    assert(le32(24) == 7 && le32(28) == 0);
}

static void put32(u32 off, u32 v) { b[off] = (u8)v; b[off+1] = (u8)(v >> 8); b[off+2] = (u8)(v >> 16); b[off+3] = (u8)(v >> 24); }
static void test_response_type(void) {
    memset(b, 0, sizeof b);
    put32(0, VGPU_RESP_OK_NODATA);
    assert(vgpu_resp_type(b) == VGPU_RESP_OK_NODATA && vgpu_resp_ok(b));
    put32(0, 0x1203);                                           /* ERR_INVALID_RESOURCE_ID */
    assert(!vgpu_resp_ok(b));
}
static void test_first_enabled_mode(void) {
    u32 w = 0, h = 0;
    memset(b, 0, sizeof b);
    put32(0, VGPU_RESP_OK_DISPLAY_INFO);
    assert(!vgpu_first_mode(b, &w, &h));                        /* no scanout enabled */
    /* pmodes[1] = {rect 0,0,1280,800, enabled 1} at 24 + 24 */
    put32(48 + 8, 1280); put32(48 + 12, 800); put32(48 + 16, 1);
    assert(vgpu_first_mode(b, &w, &h) && w == 1280 && h == 800);
    put32(0, VGPU_RESP_OK_NODATA);                              /* wrong response kind */
    assert(!vgpu_first_mode(b, &w, &h));
    assert(VGPU_DISPLAY_INFO_BYTES == 24 + 16 * 24);
}

int main(void) {
    test_display_info(); test_create_2d(); test_attach_backing_one_entry(); test_set_scanout();
    test_transfer_offset_is_the_rect_corner(); test_flush(); test_rects_are_clamped();
    test_nothing_left_emits_nothing(); test_unref_and_detach(); test_response_type(); test_first_enabled_mode();
    printf("test_vgpu_cmd: all passed\n");
    return 0;
}
