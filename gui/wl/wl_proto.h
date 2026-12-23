/* Made by tools/wlgen.py from the Wayland protocol files. Do not edit. */
#ifndef CAREOS_WL_PROTO_H
#define CAREOS_WL_PROTO_H
/* Signatures: [since] then one letter per argument: i u f(ixed) s o n(ew id) a h(fd); ? = may be null. */
typedef struct { const char *name; unsigned version, nreq; const char *const *req; } wl_iface_t;
enum {
    WLI_wl_display,
    WLI_wl_registry,
    WLI_wl_callback,
    WLI_wl_compositor,
    WLI_wl_shm_pool,
    WLI_wl_shm,
    WLI_wl_buffer,
    WLI_wl_data_offer,
    WLI_wl_data_source,
    WLI_wl_data_device,
    WLI_wl_data_device_manager,
    WLI_wl_surface,
    WLI_wl_seat,
    WLI_wl_pointer,
    WLI_wl_keyboard,
    WLI_wl_touch,
    WLI_wl_output,
    WLI_wl_region,
    WLI_wl_subcompositor,
    WLI_wl_subsurface,
    WLI_xdg_wm_base,
    WLI_xdg_positioner,
    WLI_xdg_surface,
    WLI_xdg_toplevel,
    WLI_xdg_popup,
    WLI_wp_viewporter,
    WLI_wp_viewport,
    WLI_wp_cursor_shape_manager_v1,
    WLI_wp_cursor_shape_device_v1,
    WLI_zxdg_decoration_manager_v1,
    WLI_zxdg_toplevel_decoration_v1,
    WLI_org_kde_kwin_server_decoration_manager,
    WLI_org_kde_kwin_server_decoration,
    WLI_wp_fractional_scale_manager_v1,
    WLI_wp_fractional_scale_v1,
    WLI_COUNT
};
enum { REQ_wl_display_sync = 0, REQ_wl_display_get_registry = 1 };
enum { EV_wl_display_error = 0, EV_wl_display_delete_id = 1 };
enum { REQ_wl_registry_bind = 0 };
enum { EV_wl_registry_global = 0, EV_wl_registry_global_remove = 1 };
enum { EV_wl_callback_done = 0 };
enum { REQ_wl_compositor_create_surface = 0, REQ_wl_compositor_create_region = 1 };
enum { REQ_wl_shm_pool_create_buffer = 0, REQ_wl_shm_pool_destroy = 1, REQ_wl_shm_pool_resize = 2 };
enum { REQ_wl_shm_create_pool = 0, REQ_wl_shm_release = 1 };
enum { EV_wl_shm_format = 0 };
enum { REQ_wl_buffer_destroy = 0 };
enum { EV_wl_buffer_release = 0 };
enum { REQ_wl_data_offer_accept = 0, REQ_wl_data_offer_receive = 1, REQ_wl_data_offer_destroy = 2, REQ_wl_data_offer_finish = 3, REQ_wl_data_offer_set_actions = 4 };
enum { EV_wl_data_offer_offer = 0, EV_wl_data_offer_source_actions = 1, EV_wl_data_offer_action = 2 };
enum { REQ_wl_data_source_offer = 0, REQ_wl_data_source_destroy = 1, REQ_wl_data_source_set_actions = 2 };
enum { EV_wl_data_source_target = 0, EV_wl_data_source_send = 1, EV_wl_data_source_cancelled = 2, EV_wl_data_source_dnd_drop_performed = 3, EV_wl_data_source_dnd_finished = 4, EV_wl_data_source_action = 5 };
enum { REQ_wl_data_device_start_drag = 0, REQ_wl_data_device_set_selection = 1, REQ_wl_data_device_release = 2 };
enum { EV_wl_data_device_data_offer = 0, EV_wl_data_device_enter = 1, EV_wl_data_device_leave = 2, EV_wl_data_device_motion = 3, EV_wl_data_device_drop = 4, EV_wl_data_device_selection = 5 };
enum { REQ_wl_data_device_manager_create_data_source = 0, REQ_wl_data_device_manager_get_data_device = 1 };
enum { REQ_wl_surface_destroy = 0, REQ_wl_surface_attach = 1, REQ_wl_surface_damage = 2, REQ_wl_surface_frame = 3, REQ_wl_surface_set_opaque_region = 4, REQ_wl_surface_set_input_region = 5, REQ_wl_surface_commit = 6, REQ_wl_surface_set_buffer_transform = 7, REQ_wl_surface_set_buffer_scale = 8, REQ_wl_surface_damage_buffer = 9, REQ_wl_surface_offset = 10 };
enum { EV_wl_surface_enter = 0, EV_wl_surface_leave = 1, EV_wl_surface_preferred_buffer_scale = 2, EV_wl_surface_preferred_buffer_transform = 3 };
enum { REQ_wl_seat_get_pointer = 0, REQ_wl_seat_get_keyboard = 1, REQ_wl_seat_get_touch = 2, REQ_wl_seat_release = 3 };
enum { EV_wl_seat_capabilities = 0, EV_wl_seat_name = 1 };
enum { REQ_wl_pointer_set_cursor = 0, REQ_wl_pointer_release = 1 };
enum { EV_wl_pointer_enter = 0, EV_wl_pointer_leave = 1, EV_wl_pointer_motion = 2, EV_wl_pointer_button = 3, EV_wl_pointer_axis = 4, EV_wl_pointer_frame = 5, EV_wl_pointer_axis_source = 6, EV_wl_pointer_axis_stop = 7, EV_wl_pointer_axis_discrete = 8, EV_wl_pointer_axis_value120 = 9, EV_wl_pointer_axis_relative_direction = 10 };
enum { REQ_wl_keyboard_release = 0 };
enum { EV_wl_keyboard_keymap = 0, EV_wl_keyboard_enter = 1, EV_wl_keyboard_leave = 2, EV_wl_keyboard_key = 3, EV_wl_keyboard_modifiers = 4, EV_wl_keyboard_repeat_info = 5 };
enum { REQ_wl_touch_release = 0 };
enum { EV_wl_touch_down = 0, EV_wl_touch_up = 1, EV_wl_touch_motion = 2, EV_wl_touch_frame = 3, EV_wl_touch_cancel = 4, EV_wl_touch_shape = 5, EV_wl_touch_orientation = 6 };
enum { REQ_wl_output_release = 0 };
enum { EV_wl_output_geometry = 0, EV_wl_output_mode = 1, EV_wl_output_done = 2, EV_wl_output_scale = 3, EV_wl_output_name = 4, EV_wl_output_description = 5 };
enum { REQ_wl_region_destroy = 0, REQ_wl_region_add = 1, REQ_wl_region_subtract = 2 };
enum { REQ_wl_subcompositor_destroy = 0, REQ_wl_subcompositor_get_subsurface = 1 };
enum { REQ_wl_subsurface_destroy = 0, REQ_wl_subsurface_set_position = 1, REQ_wl_subsurface_place_above = 2, REQ_wl_subsurface_place_below = 3, REQ_wl_subsurface_set_sync = 4, REQ_wl_subsurface_set_desync = 5 };
enum { REQ_xdg_wm_base_destroy = 0, REQ_xdg_wm_base_create_positioner = 1, REQ_xdg_wm_base_get_xdg_surface = 2, REQ_xdg_wm_base_pong = 3 };
enum { EV_xdg_wm_base_ping = 0 };
enum { REQ_xdg_positioner_destroy = 0, REQ_xdg_positioner_set_size = 1, REQ_xdg_positioner_set_anchor_rect = 2, REQ_xdg_positioner_set_anchor = 3, REQ_xdg_positioner_set_gravity = 4, REQ_xdg_positioner_set_constraint_adjustment = 5, REQ_xdg_positioner_set_offset = 6, REQ_xdg_positioner_set_reactive = 7, REQ_xdg_positioner_set_parent_size = 8, REQ_xdg_positioner_set_parent_configure = 9 };
enum { REQ_xdg_surface_destroy = 0, REQ_xdg_surface_get_toplevel = 1, REQ_xdg_surface_get_popup = 2, REQ_xdg_surface_set_window_geometry = 3, REQ_xdg_surface_ack_configure = 4 };
enum { EV_xdg_surface_configure = 0 };
enum { REQ_xdg_toplevel_destroy = 0, REQ_xdg_toplevel_set_parent = 1, REQ_xdg_toplevel_set_title = 2, REQ_xdg_toplevel_set_app_id = 3, REQ_xdg_toplevel_show_window_menu = 4, REQ_xdg_toplevel_move = 5, REQ_xdg_toplevel_resize = 6, REQ_xdg_toplevel_set_max_size = 7, REQ_xdg_toplevel_set_min_size = 8, REQ_xdg_toplevel_set_maximized = 9, REQ_xdg_toplevel_unset_maximized = 10, REQ_xdg_toplevel_set_fullscreen = 11, REQ_xdg_toplevel_unset_fullscreen = 12, REQ_xdg_toplevel_set_minimized = 13 };
enum { EV_xdg_toplevel_configure = 0, EV_xdg_toplevel_close = 1, EV_xdg_toplevel_configure_bounds = 2, EV_xdg_toplevel_wm_capabilities = 3 };
enum { REQ_xdg_popup_destroy = 0, REQ_xdg_popup_grab = 1, REQ_xdg_popup_reposition = 2 };
enum { EV_xdg_popup_configure = 0, EV_xdg_popup_popup_done = 1, EV_xdg_popup_repositioned = 2 };
enum { REQ_wp_viewporter_destroy = 0, REQ_wp_viewporter_get_viewport = 1 };
enum { REQ_wp_viewport_destroy = 0, REQ_wp_viewport_set_source = 1, REQ_wp_viewport_set_destination = 2 };
enum { REQ_wp_cursor_shape_manager_v1_destroy = 0, REQ_wp_cursor_shape_manager_v1_get_pointer = 1, REQ_wp_cursor_shape_manager_v1_get_tablet_tool_v2 = 2 };
enum { REQ_wp_cursor_shape_device_v1_destroy = 0, REQ_wp_cursor_shape_device_v1_set_shape = 1 };
enum { REQ_zxdg_decoration_manager_v1_destroy = 0, REQ_zxdg_decoration_manager_v1_get_toplevel_decoration = 1 };
enum { REQ_zxdg_toplevel_decoration_v1_destroy = 0, REQ_zxdg_toplevel_decoration_v1_set_mode = 1, REQ_zxdg_toplevel_decoration_v1_unset_mode = 2 };
enum { EV_zxdg_toplevel_decoration_v1_configure = 0 };
enum { REQ_org_kde_kwin_server_decoration_manager_create = 0 };
enum { EV_org_kde_kwin_server_decoration_manager_default_mode = 0 };
enum { REQ_org_kde_kwin_server_decoration_release = 0, REQ_org_kde_kwin_server_decoration_request_mode = 1 };
enum { EV_org_kde_kwin_server_decoration_mode = 0 };
enum { REQ_wp_fractional_scale_manager_v1_destroy = 0, REQ_wp_fractional_scale_manager_v1_get_fractional_scale = 1 };
enum { REQ_wp_fractional_scale_v1_destroy = 0 };
enum { EV_wp_fractional_scale_v1_preferred_scale = 0 };
#ifdef WL_PROTO_TABLES
static const char *const wlr_wl_display[] = { "n", "n" };
static const char *const wlr_wl_registry[] = { "usun" };
static const char *const wlr_wl_compositor[] = { "n", "n" };
static const char *const wlr_wl_shm_pool[] = { "niiiiu", "", "i" };
static const char *const wlr_wl_shm[] = { "nhi", "2" };
static const char *const wlr_wl_buffer[] = { "" };
static const char *const wlr_wl_data_offer[] = { "u?s", "sh", "", "3", "3uu" };
static const char *const wlr_wl_data_source[] = { "s", "", "3u" };
static const char *const wlr_wl_data_device[] = { "?oo?ou", "?ou", "2" };
static const char *const wlr_wl_data_device_manager[] = { "n", "no" };
static const char *const wlr_wl_surface[] = { "", "?oii", "iiii", "n", "?o", "?o", "", "2i", "3i", "4iiii", "5ii" };
static const char *const wlr_wl_seat[] = { "n", "n", "n", "5" };
static const char *const wlr_wl_pointer[] = { "u?oii", "3" };
static const char *const wlr_wl_keyboard[] = { "3" };
static const char *const wlr_wl_touch[] = { "3" };
static const char *const wlr_wl_output[] = { "3" };
static const char *const wlr_wl_region[] = { "", "iiii", "iiii" };
static const char *const wlr_wl_subcompositor[] = { "", "noo" };
static const char *const wlr_wl_subsurface[] = { "", "ii", "o", "o", "", "" };
static const char *const wlr_xdg_wm_base[] = { "", "n", "no", "u" };
static const char *const wlr_xdg_positioner[] = { "", "ii", "iiii", "u", "u", "u", "ii", "3", "3ii", "3u" };
static const char *const wlr_xdg_surface[] = { "", "n", "n?oo", "iiii", "u" };
static const char *const wlr_xdg_toplevel[] = { "", "?o", "s", "s", "ouii", "ou", "ouu", "ii", "ii", "", "", "?o", "", "" };
static const char *const wlr_xdg_popup[] = { "", "ou", "3ou" };
static const char *const wlr_wp_viewporter[] = { "", "no" };
static const char *const wlr_wp_viewport[] = { "", "ffff", "ii" };
static const char *const wlr_wp_cursor_shape_manager_v1[] = { "", "no", "no" };
static const char *const wlr_wp_cursor_shape_device_v1[] = { "", "uu" };
static const char *const wlr_zxdg_decoration_manager_v1[] = { "", "no" };
static const char *const wlr_zxdg_toplevel_decoration_v1[] = { "", "u", "" };
static const char *const wlr_org_kde_kwin_server_decoration_manager[] = { "no" };
static const char *const wlr_org_kde_kwin_server_decoration[] = { "", "u" };
static const char *const wlr_wp_fractional_scale_manager_v1[] = { "", "no" };
static const char *const wlr_wp_fractional_scale_v1[] = { "" };
static const wl_iface_t wl_ifaces[WLI_COUNT] = {
    [WLI_wl_display] = { "wl_display", 1, 2, wlr_wl_display },
    [WLI_wl_registry] = { "wl_registry", 1, 1, wlr_wl_registry },
    [WLI_wl_callback] = { "wl_callback", 1, 0, 0 },
    [WLI_wl_compositor] = { "wl_compositor", 6, 2, wlr_wl_compositor },
    [WLI_wl_shm_pool] = { "wl_shm_pool", 2, 3, wlr_wl_shm_pool },
    [WLI_wl_shm] = { "wl_shm", 2, 2, wlr_wl_shm },
    [WLI_wl_buffer] = { "wl_buffer", 1, 1, wlr_wl_buffer },
    [WLI_wl_data_offer] = { "wl_data_offer", 3, 5, wlr_wl_data_offer },
    [WLI_wl_data_source] = { "wl_data_source", 3, 3, wlr_wl_data_source },
    [WLI_wl_data_device] = { "wl_data_device", 3, 3, wlr_wl_data_device },
    [WLI_wl_data_device_manager] = { "wl_data_device_manager", 3, 2, wlr_wl_data_device_manager },
    [WLI_wl_surface] = { "wl_surface", 6, 11, wlr_wl_surface },
    [WLI_wl_seat] = { "wl_seat", 9, 4, wlr_wl_seat },
    [WLI_wl_pointer] = { "wl_pointer", 9, 2, wlr_wl_pointer },
    [WLI_wl_keyboard] = { "wl_keyboard", 9, 1, wlr_wl_keyboard },
    [WLI_wl_touch] = { "wl_touch", 9, 1, wlr_wl_touch },
    [WLI_wl_output] = { "wl_output", 4, 1, wlr_wl_output },
    [WLI_wl_region] = { "wl_region", 1, 3, wlr_wl_region },
    [WLI_wl_subcompositor] = { "wl_subcompositor", 1, 2, wlr_wl_subcompositor },
    [WLI_wl_subsurface] = { "wl_subsurface", 1, 6, wlr_wl_subsurface },
    [WLI_xdg_wm_base] = { "xdg_wm_base", 7, 4, wlr_xdg_wm_base },
    [WLI_xdg_positioner] = { "xdg_positioner", 7, 10, wlr_xdg_positioner },
    [WLI_xdg_surface] = { "xdg_surface", 7, 5, wlr_xdg_surface },
    [WLI_xdg_toplevel] = { "xdg_toplevel", 7, 14, wlr_xdg_toplevel },
    [WLI_xdg_popup] = { "xdg_popup", 7, 3, wlr_xdg_popup },
    [WLI_wp_viewporter] = { "wp_viewporter", 1, 2, wlr_wp_viewporter },
    [WLI_wp_viewport] = { "wp_viewport", 1, 3, wlr_wp_viewport },
    [WLI_wp_cursor_shape_manager_v1] = { "wp_cursor_shape_manager_v1", 2, 3, wlr_wp_cursor_shape_manager_v1 },
    [WLI_wp_cursor_shape_device_v1] = { "wp_cursor_shape_device_v1", 2, 2, wlr_wp_cursor_shape_device_v1 },
    [WLI_zxdg_decoration_manager_v1] = { "zxdg_decoration_manager_v1", 1, 2, wlr_zxdg_decoration_manager_v1 },
    [WLI_zxdg_toplevel_decoration_v1] = { "zxdg_toplevel_decoration_v1", 1, 3, wlr_zxdg_toplevel_decoration_v1 },
    [WLI_org_kde_kwin_server_decoration_manager] = { "org_kde_kwin_server_decoration_manager", 1, 1, wlr_org_kde_kwin_server_decoration_manager },
    [WLI_org_kde_kwin_server_decoration] = { "org_kde_kwin_server_decoration", 1, 2, wlr_org_kde_kwin_server_decoration },
    [WLI_wp_fractional_scale_manager_v1] = { "wp_fractional_scale_manager_v1", 1, 2, wlr_wp_fractional_scale_manager_v1 },
    [WLI_wp_fractional_scale_v1] = { "wp_fractional_scale_v1", 1, 1, wlr_wp_fractional_scale_v1 },
};
#endif
#endif
