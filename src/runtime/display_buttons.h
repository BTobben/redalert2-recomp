/* Extra controls in RA2's existing Options and Game Controls dialogs. */
#pragma once
#include <stdio.h>
#include "battle_zoom.h"
#include "resolutions.h"
#include "supersampling.h"

enum { DISPLAY_FILTER = 32001, DISPLAY_UI_SCALE, DISPLAY_VOXELS, DISPLAY_RESOLUTION, DISPLAY_SAMPLING = 32006 };
enum { FILTER_CHOICES = 5, VOXEL_CHOICES = 4 };
enum { WW_COMBO_APPEND = 0x4BC, COMBO_GET_SELECTION = 0x147, COMBO_SET_SELECTION = 0x14E };
enum { DISPLAY_MAIN_DIALOG = 0xD5, DISPLAY_BATTLE_DIALOG = 0xBBB };
typedef struct { int x,y,w,h; } display_rect;

static display_window display_child(display_window parent, int id);
static display_rect display_bounds(display_window window);
static display_window display_relative(display_window window, int first);
static void display_create(display_window parent, int id);
static void display_position(display_window window, display_rect rect);
static void display_add_choice(display_window window, const char *label);
static int display_combo_message(display_window window, unsigned message, unsigned value);
int ra2_display_filter(void);
int ra2_display_ui_scaling(void);
int ra2_display_ui_scale(void);
void ra2_set_display_ui_scale(int index);
void ra2_set_display_filter(int index);
int ra2_display_voxels(void);
void ra2_set_display_voxels(int index);
int ra2_display_live(void);
int ra2_display_resolution(void);
void ra2_set_display_resolution(int index);
int ra2_display_sampling_supported(void);
int ra2_display_sampling(void);
void ra2_set_display_sampling(int index);

static int display_dialog(unsigned id) {
    return id == DISPLAY_MAIN_DIALOG || id == DISPLAY_BATTLE_DIALOG;
}

static void display_init(display_window h) {
    /* During WM_INITDIALOG the resource ID is unavailable in the Linux
     * host. Match the stock controls of these two dialogs only. */
    int main_options = display_child(h,1774) && display_child(h,1773) && display_child(h,1323);
    int battle_controls = display_child(h,1324) && display_child(h,1325) &&
        display_child(h,1813) && display_child(h,1538);
    if ((!main_options && !battle_controls) || display_child(h,DISPLAY_FILTER)) return;
    display_create(h,DISPLAY_FILTER);
    if (ra2_display_ui_scaling()) display_create(h,DISPLAY_UI_SCALE);
    display_create(h,DISPLAY_VOXELS);
    if (battle_controls && ra2_display_live()) display_create(h,DISPLAY_RESOLUTION);
    if (ra2_display_sampling_supported()) display_create(h,DISPLAY_SAMPLING);
}

/* Stock labels have duplicate IDs. Move everything in the three sections
 * by its location, leaving the sidebar and tooltip strip in their places. */
static void display_make_room(display_window h, display_rect base, int content_right) {
    int first_y = display_bounds(display_child(h,1775)).y;
    int last_y = display_bounds(display_child(h,1334)).y;
    for (display_window child = display_relative(h,1); child; child = display_relative(child,0)) {
        display_rect r = display_bounds(child);
        if (r.x >= base.x && r.x < content_right && r.y >= first_y && r.y <= last_y) {
            r.x -= base.x;
            r.y += 39 - base.y;
            display_position(child,r);
        }
    }
}

static void display_layout(display_window h, unsigned id) {
    static const char *const filters[] = {"Sharp", "Smooth", "CRT", "Nearest", "Integer"};
    display_window filter = display_child(h,DISPLAY_FILTER);
    display_window ui = display_child(h,DISPLAY_UI_SCALE);
    display_window voxels = display_child(h,DISPLAY_VOXELS);
    display_window resolution = display_child(h,DISPLAY_RESOLUTION);
    display_window sampling = display_child(h,DISPLAY_SAMPLING);
    if (!filter || !voxels) return;

    int main_options = id == DISPLAY_MAIN_DIALOG;
    display_rect base = display_bounds(h);
    display_rect anchor = display_bounds(display_child(h,main_options ? 1323 : 1322));
    int width = main_options ? anchor.w : 178;
    int x = main_options ? anchor.x - base.x : display_bounds(display_child(h,1537)).x - base.x;
    int y = anchor.y + anchor.h - base.y + (main_options ? 5 : 14);
    int second_x = main_options ? display_bounds(display_child(h,1773)).x - base.x
                                : x + width + 18;
    if (main_options) {
        display_make_room(h,base,base.x + second_x + width + 60);
        /* There are two free columns below the original display controls. */
        if (sampling) display_position(sampling,(display_rect){second_x,y+29,width,148});
    } else if (sampling) {
        display_position(sampling,(display_rect){second_x,y+58,width,148});
    }
    display_position(filter,(display_rect){x,y,width,148});
    if (ui) display_position(ui,(display_rect){second_x,y,width,180});

    display_position(voxels,(display_rect){x,y+29,width,148});
    if (resolution) display_position(resolution,(display_rect){second_x,y+29,width,260});

    for (int i = 0; i < FILTER_CHOICES; i++) {
        char label[32];
        snprintf(label,sizeof label,"Filter: %s",filters[i]);
        display_add_choice(filter,label);
    }
    if (ui) {
        for (int i = 0; i < RA2_UI_SCALE_CHOICES; ++i) display_add_choice(ui,battle_ui_options[i].label);
        display_combo_message(ui,COMBO_SET_SELECTION,ra2_display_ui_scale());
    }
    if (sampling) {
        for (int i = 0; i < RENDER_SAMPLE_CHOICES; ++i) display_add_choice(sampling,render_sample_labels[i]);
        display_combo_message(sampling,COMBO_SET_SELECTION,ra2_display_sampling());
    }
    static const char *const voxel_modes[VOXEL_CHOICES] = {
        "HD vehicles: Off", "HD vehicles: 2x", "HD vehicles: 3x", "HD vehicles: Smooth 1x"
    };
    for (int i = 0; i < VOXEL_CHOICES; ++i) display_add_choice(voxels,voxel_modes[i]);
    if (resolution) {
        display_add_choice(resolution,"Resolution: Current");
        display_add_choice(resolution,"Resolution: Auto");
        display_add_choice(resolution,"Resolution: This display");
        for (int i = 0; i < NRES; ++i) {
            char label[40];
            snprintf(label,sizeof label,"Resolution: %d x %d",k_res[i][0],k_res[i][1]);
            display_add_choice(resolution,label);
        }
        display_combo_message(resolution,COMBO_SET_SELECTION,ra2_display_resolution());
    }
    display_combo_message(voxels,COMBO_SET_SELECTION,ra2_display_voxels());
    display_combo_message(filter,COMBO_SET_SELECTION,ra2_display_filter());
}

static int display_command(display_window h, unsigned command, display_window source) {
    unsigned id = command & 0xffff;
    if ((id < DISPLAY_FILTER || id > DISPLAY_RESOLUTION) && id != DISPLAY_SAMPLING) return 0;
    if (!source || source != display_child(h,id)) return 0;
    if (command >> 16 == 1) { /* CBN_SELCHANGE */
        int index = display_combo_message(source,COMBO_GET_SELECTION,0);
        if (id == DISPLAY_FILTER && index >= 0 && index < FILTER_CHOICES) ra2_set_display_filter(index);
        if (id == DISPLAY_UI_SCALE && index >= 0 && index < RA2_UI_SCALE_CHOICES)
            ra2_set_display_ui_scale(index);
        if (id == DISPLAY_VOXELS && index >= 0 && index < VOXEL_CHOICES) ra2_set_display_voxels(index);
        if (id == DISPLAY_SAMPLING && index >= 0 && index < RENDER_SAMPLE_CHOICES)
            ra2_set_display_sampling(index);
        if (id == DISPLAY_RESOLUTION) {
            if (index > 0 && index < NRES + RES_PRESET_START) ra2_set_display_resolution(index);
            display_combo_message(source,COMBO_SET_SELECTION,ra2_display_resolution());
        }
    }
    return 1;
}
