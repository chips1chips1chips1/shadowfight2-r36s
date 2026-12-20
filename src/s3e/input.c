/* s3ePointer, s3eKeyboard, s3eAccelerometer.
 *
 * The game only imports the callback-registration side of s3ePointer, so
 * touches are delivered as events: each s3eDeviceYield samples the
 * platform and calls the registered callbacks for every change.
 *
 * s3ePointerCallback: 0 BUTTON_EVENT, 1 MOTION_EVENT, 2 TOUCH_EVENT,
 * 3 TOUCH_MOTION_EVENT. Event structs as in s3ePointer.h.
 *
 * The R36S has no touch screen, so every touch here is synthesised:
 *
 *  - Menus, map, shop: a cursor (drawn by the platform) driven by the left
 *    stick / D-pad / right stick. The bottom face button holds a touch under
 *    it, so taps, drags and scrolling all work.
 *  - Fights: the game's controls are on-screen only and are never drawn
 *    (hud.c erases them). Physical buttons become virtual touches on the
 *    hidden controls: the stick or D-pad drags the joystick, face buttons
 *    hold the attack buttons, L1 and R1 dash.
 *
 * Which pad button does what is read from settings.txt in the port folder (written with the defaults on
 * first launch). SELECT toggles the cursor by default. With cursor_auto = 1 (the default) it is
 * switched off when a fight starts and on when it ends, and START in a
 * fight also switches it on, so the pause menu can be used.
 *
 * Where the hidden fight controls sit follows from the game's own layout
 * (docs/RE_NOTES.md, "Fight button panel"): a panel scaled 1.32 x H/768
 * anchored near the bottom right corner. It is computed for the surface
 * size; data/layout.txt can override it ("layout = manual").
 */
#define _GNU_SOURCE
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct { int32_t button, pressed, x, y; } s3ePointerEvent;
typedef struct { int32_t x, y; } s3ePointerMotionEvent;
typedef struct { uint32_t id, pressed; int32_t x, y; } s3ePointerTouchEvent;
typedef struct { uint32_t id; int32_t x, y; } s3ePointerTouchMotionEvent;
typedef struct { int32_t key, pressed; } s3eKeyboardEvent;

static struct { s3eCallback fn; void *ud; } s_ptr_cb[4], s_key_cb[2];
static sf_input s_prev;
static uint8_t s_keys[256];   /* no pad button is a key: all zero */

static void fire(s3eCallback fn, void *ud, void *ev)
{
    if (fn)
        fn(ev, ud);
}

static int find_touch(const sf_input *in, int id)
{
    int i;
    for (i = 0; i < in->touch_count; i++)
        if (in->touch[i].id == id)
            return i;
    return -1;
}

/* --- settings -------------------------------------------------------------- */

#define VPAD_ID 200
#define SETTINGS_VERSION 12   /* 12: controls and settings.txt moved to the port folder, layout.txt split off; older files are replaced */

enum { V_PUNCH, V_KICK, V_RANGED, V_MAGIC, V_PAUSE, V_NBUTTONS };
/* Which pad button presses each is set in settings.txt (the btn field is only the default). */
static struct { const char *name; uint32_t btn; int x, y; } s_vbtn[V_NBUTTONS] = {
    { "punch",  SF_BTN_CIRCLE,   0, 0 },
    { "kick",   SF_BTN_CROSS,    0, 0 },
    { "ranged", SF_BTN_SQUARE,   0, 0 },
    { "magic",  SF_BTN_TRIANGLE, 0, 0 },
    { "pause",  SF_BTN_START,    0, 0 },
};
/* --- button bindings (settings.txt) ---------------------------------------- */

enum {
    A_PUNCH, A_KICK, A_RANGED, A_MAGIC, A_DASH_LEFT, A_DASH_RIGHT, A_PAUSE,
    A_CURSOR_TOGGLE, A_CURSOR_CLICK, A_CURSOR_SLOW, A_CURSOR_FAST, A_NACTIONS
};

/* name in settings.txt, default buttons (same names), and the mask in use. */
static struct { const char *name; const char *def; uint32_t mask; } s_act[A_NACTIONS] = {
    { "punch",         "A",      0 },
    { "kick",          "B",      0 },
    { "ranged",        "Y",      0 },
    { "magic",         "X",      0 },
    { "dash_left",     "L1, L2", 0 },
    { "dash_right",    "R1, R2", 0 },
    { "pause",         "START",  0 },
    { "cursor_toggle", "SELECT", 0 },
    { "cursor_click",  "B",      0 },
    { "cursor_slow",   "R2",     0 },
    { "cursor_fast",   "L2",     0 },
};

static const struct { const char *name; uint32_t bit; } s_btn_names[] = {
    /* As printed on the R36S, which is laid out like a SNES pad: A right, B bottom, X top, Y left.
     * (CROSS is the bottom button, CIRCLE right, SQUARE left, TRIANGLE top.) */
    { "A", SF_BTN_CIRCLE },   { "B", SF_BTN_CROSS },   { "X", SF_BTN_TRIANGLE }, { "Y", SF_BTN_SQUARE },
    { "SOUTH", SF_BTN_CROSS }, { "EAST", SF_BTN_CIRCLE }, { "WEST", SF_BTN_SQUARE }, { "NORTH", SF_BTN_TRIANGLE },
    { "L1", SF_BTN_L },       { "R1", SF_BTN_R },      { "L2", SF_BTN_L2 },     { "R2", SF_BTN_R2 },
    { "L", SF_BTN_L },        { "R", SF_BTN_R },
    { "START", SF_BTN_START }, { "SELECT", SF_BTN_SELECT }, { "BACK", SF_BTN_SELECT },
    { "UP", SF_BTN_UP },      { "DOWN", SF_BTN_DOWN }, { "LEFT", SF_BTN_LEFT }, { "RIGHT", SF_BTN_RIGHT },
    { "DPAD_UP", SF_BTN_UP }, { "DPAD_DOWN", SF_BTN_DOWN }, { "DPAD_LEFT", SF_BTN_LEFT },
    { "DPAD_RIGHT", SF_BTN_RIGHT },
};

static int parse_buttons(const char *list, uint32_t *mask)
{
    char buf[160], *tok, *save = NULL;
    uint32_t m = 0;
    int ok = 0, bad = 0;
    size_t i;

    snprintf(buf, sizeof(buf), "%s", list);
    for (tok = strtok_r(buf, " \t\r\n,", &save); tok; tok = strtok_r(NULL, " \t\r\n,", &save)) {
        int found = 0;
        if (!strcasecmp(tok, "none") || !strcasecmp(tok, "off")) {
            ok = 1;
            continue;
        }
        for (i = 0; i < sizeof(s_btn_names) / sizeof(s_btn_names[0]); i++)
            if (!strcasecmp(tok, s_btn_names[i].name)) {
                m |= s_btn_names[i].bit;
                found = 1;
                break;
            }
        if (found)
            ok = 1;
        else {
            LOGW("controls: unknown button \"%s\" ignored", tok);
            bad = 1;
        }
    }
    if (!ok)
        return -1;
    (void)bad;
    *mask = m;
    return 0;
}

static void controls_defaults(void)
{
    int i;
    for (i = 0; i < A_NACTIONS; i++)
        parse_buttons(s_act[i].def, &s_act[i].mask);
}

/* The defaults, then whatever the controls section of settings.txt changes ("dash left" and
 * "dash_left" both work). A line that names no valid button keeps that action's default. */
static void load_controls(const char *path)
{
    char line[200], *eq, *key, *val, *end, *c;
    FILE *f;
    int i, n = 0;

    controls_defaults();
    if (!(f = fopen(path, "r")))
        return;
    while (fgets(line, sizeof(line), f)) {
        for (key = line; *key == ' ' || *key == '\t'; key++)
            ;
        if (*key == '#' || *key == '\n' || *key == '\r' || !*key || !(eq = strchr(key, '=')))
            continue;
        *eq = 0;
        val = eq + 1;
        for (end = key + strlen(key); end > key && (end[-1] == ' ' || end[-1] == '\t'); end--)
            ;
        *end = 0;
        for (c = key; *c; c++)
            if (*c == ' ' || *c == '\t')
                *c = '_';
        for (i = 0; i < A_NACTIONS; i++)
            if (!strcasecmp(key, s_act[i].name))
                break;
        if (i == A_NACTIONS)
            continue;   /* some other setting */
        if (parse_buttons(val, &s_act[i].mask) != 0) {
            LOGW("settings: %s has no valid button, keeping the default (%s)", s_act[i].name, s_act[i].def);
            parse_buttons(s_act[i].def, &s_act[i].mask);
        } else {
            n++;
        }
    }
    fclose(f);
    LOGI("settings: %d button bindings from %s", n, path);
}

static int s_joy_x, s_joy_y, s_joy_r, s_deadzone = 40;
static int s_manual_layout;

static int s_cheats = 1;          /* cheats panel and unlimited energy (patches.c) */
static int s_remove_online = 1;   /* no online pop-ups (quests.c) */
static int s_cursor_auto = 1;     /* cursor off in fights, on elsewhere */
static int s_cursor_start = 1;    /* cursor on at launch */
static int s_cursor_speed = 760;  /* pixels per second at full stick, at 640 wide */

static void ensure_settings(void);

/* The fight controls are never drawn on this device. */
int sf_touch_controls_shown(void) { return 0; }

int sf_option_cheats(void)
{
    ensure_settings();
    return s_cheats;
}

int sf_option_remove_online(void)
{
    ensure_settings();
    return s_remove_online;
}

/* Defaults for the surface size, from the Vita measurements (960x544, panel
 * scale 0.935 = 1.32 x 544/768, origin 930.9,515.2) re-expressed in design
 * units: the game lays out for a 768-high canvas and scales by H/768. */
static void default_layout(void)
{
    float s0 = (float)sf_screen_h / 768.0f;   /* canvas -> screen */
    float ps = 1.32f * s0;                    /* fight panel scale (Large) */
    float ox = (float)sf_screen_w - 41.08f * s0;
    float oy = (float)sf_screen_h - 40.66f * s0;
    const float bw = 103.0f, bh = 103.0f;

    /* panel units: y up, button centres */
    s_vbtn[V_KICK].x   = (int)(ox - 140.0f * ps + 0.5f);
    s_vbtn[V_KICK].y   = (int)(oy - (bh / 2) * ps + 0.5f);
    s_vbtn[V_PUNCH].x  = (int)(ox - (bw / 2) * ps + 0.5f);
    s_vbtn[V_PUNCH].y  = (int)(oy - 140.0f * ps + 0.5f);
    s_vbtn[V_RANGED].x = (int)(ox + (-140.0f - 35.0f) * ps + 0.5f);
    s_vbtn[V_RANGED].y = (int)(oy - (bh / 2 + 117.0f) * ps + 0.5f);
    s_vbtn[V_MAGIC].x  = (int)(ox + (-bw / 2 - 35.0f) * ps + 0.5f);
    s_vbtn[V_MAGIC].y  = (int)(oy - (140.0f + 117.0f) * ps + 0.5f);
    s_vbtn[V_PAUSE].x  = sf_screen_w / 2;
    s_vbtn[V_PAUSE].y  = (int)(35.3f * s0 + 0.5f);
    s_joy_x = (int)(193.4f * s0 + 0.5f);
    s_joy_y = sf_screen_h - (int)(196.2f * s0 + 0.5f);
    s_joy_r = (int)(91.8f * s0 + 0.5f);
}

static void settings_path(char *path, size_t n)
{
    snprintf(path, n, "%s/settings.txt", sf_root_dir);   /* next to the launcher's data folder, easy to find */
}

static void layout_path(char *path, size_t n)
{
    snprintf(path, n, "%s/layout.txt", sf_data_dir);
}

static void write_text_file(const char *path, char *buf, size_t len)
{
    if (buf) {
        if (sf_write_file_atomic(path, buf, len) != 0)
            LOGW("settings: could not write %s", path);
        free(buf);
    }
}

static void save_settings(void)
{
    char path[300];
    char *buf = NULL;
    size_t buflen = 0;
    FILE *f;
    int i;

    settings_path(path, sizeof(path));
    if (!(f = open_memstream(&buf, &buflen)))
        return;
    fprintf(f,
        "# Shadow Fight 2 for the R36S - settings.\n"
        "# Change a value, save this file and start the game again. Delete the file to get the defaults back.\n"
        "version = %d\n"
        "#\n"
        "# ===== CONTROLS =====\n"
        "# One line per action:   action = BUTTON\n"
        "# Put several buttons on a line (separated by commas) and any one of them does the action.\n"
        "# NONE turns an action off. Not case sensitive.\n"
        "# Buttons: A B X Y  L1 R1 L2 R2  START SELECT  UP DOWN LEFT RIGHT (the D-pad)\n"
        "#   A B X Y are the face buttons as printed on the R36S: A = right, B = bottom, X = top, Y = left.\n"
        "#   (SOUTH EAST WEST NORTH name them by position instead, if your device is labelled differently.)\n"
        "# Walking is always the left stick and the D-pad. Quitting is Hotkey + Start in the launcher.\n"
        "#\n"
        "# In a fight:\n",
        SETTINGS_VERSION);
    for (i = A_PUNCH; i <= A_PAUSE; i++)
        fprintf(f, "%s = %s\n", s_act[i].name, s_act[i].def);
    fprintf(f,
        "#\n"
        "# Menus, map and shop (the cursor):\n"
        "#   cursor_toggle shows or hides it, cursor_click is the \"finger\" (hold to drag or scroll),\n"
        "#   cursor_slow / cursor_fast change its speed while held.\n");
    for (i = A_CURSOR_TOGGLE; i < A_NACTIONS; i++)
        fprintf(f, "%s = %s\n", s_act[i].name, s_act[i].def);
    fprintf(f,
        "#\n"
        "# ===== CURSOR =====\n"
        "# cursor_auto = 1: hidden during a fight, shown everywhere else (pause shows it again for the\n"
        "#                  pause menu). 0: only cursor_toggle changes it.\n"
        "cursor_auto = %d\n"
        "# 1: the cursor is on when the game starts.\n"
        "cursor_start = %d\n"
        "# Cursor speed in pixels per second at full stick (scaled to the screen width).\n"
        "cursor_speed = %d\n"
        "#\n"
        "# ===== GENERAL =====\n"
        "# How far the stick must move before the fighter walks (0-127). Raise it if the fighter drifts.\n"
        "stick_deadzone = %d\n"
        "# Screen size in pixels. 640x480 is the R36S panel (4:3, what the game was designed for).\n"
        "# Other panels: use their native size.\n"
        "screen_size = %dx%d\n"
        "# 1: unlimited energy, and a button in the shop to a panel with coins, gems and a progress reset.\n"
        "cheats = %d\n"
        "# 1: skip the pop-ups that need the internet.\n"
        "remove_online = %d\n",
        s_cursor_auto, s_cursor_start, s_cursor_speed, s_deadzone, sf_screen_w, sf_screen_h,
        s_cheats, s_remove_online);
    fclose(f);   /* finishes buf */
    write_text_file(path, buf, buflen);
}

/* Where the hidden fight controls are pressed, in screen pixels. Players never see those buttons,
 * so this lives in data/layout.txt rather than in settings.txt. Written once; "layout = auto"
 * works the positions out from the screen size. */
static void save_layout(void)
{
    char path[300];
    char *buf = NULL;
    size_t buflen = 0;
    FILE *f;
    int i;

    layout_path(path, sizeof(path));
    if (!(f = open_memstream(&buf, &buflen)))
        return;
    fprintf(f,
        "# Shadow Fight 2 for the R36S - where the pad presses the game's hidden fight controls.\n"
        "# You should not need this file: the pad buttons you choose in settings.txt are what you use.\n"
        "# auto works the positions out from the screen size. Set \"layout = manual\" to use the pixel\n"
        "# numbers below instead. Delete this file to get the defaults back.\n"
        "layout = %s\n"
        "# joystick = centre x, centre y, drag radius\n"
        "joystick = %d %d %d\n",
        s_manual_layout ? "manual" : "auto", s_joy_x, s_joy_y, s_joy_r);
    for (i = 0; i < V_NBUTTONS; i++)
        fprintf(f, "%s = %d %d\n", s_vbtn[i].name, s_vbtn[i].x, s_vbtn[i].y);
    fclose(f);
    write_text_file(path, buf, buflen);
}

static void load_layout(void)
{
    char path[300], line[160], name[32], word[32];
    FILE *f;
    int i, x, y, r;

    default_layout();
    layout_path(path, sizeof(path));
    if (!(f = fopen(path, "r"))) {
        save_layout();
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#')
            continue;
        if (sscanf(line, " layout = %31s", word) == 1) { s_manual_layout = !strcmp(word, "manual"); continue; }
        if (sscanf(line, " joystick = %d %d %d", &x, &y, &r) == 3) {
            if (s_manual_layout) { s_joy_x = x; s_joy_y = y; s_joy_r = r; }
            continue;
        }
        if (sscanf(line, " %31[a-z_] = %d %d", name, &x, &y) == 3 && s_manual_layout)
            for (i = 0; i < V_NBUTTONS; i++)
                if (!strcmp(name, s_vbtn[i].name)) {
                    s_vbtn[i].x = x;
                    s_vbtn[i].y = y;
                }
    }
    fclose(f);
}

static int parse_settings_file(FILE *f)
{
    char line[200];
    int x;

    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#')
            continue;
        if (sscanf(line, " cursor_auto = %d", &x) == 1) { s_cursor_auto = x != 0; continue; }
        if (sscanf(line, " cursor_start = %d", &x) == 1) { s_cursor_start = x != 0; continue; }
        if (sscanf(line, " cursor_speed = %d", &x) == 1) { s_cursor_speed = x > 20 ? x : 20; continue; }
        if (sscanf(line, " stick_deadzone = %d", &x) == 1) { s_deadzone = x < 0 ? 0 : x > 120 ? 120 : x; continue; }
        if (sscanf(line, " cheats = %d", &x) == 1) { s_cheats = x != 0; continue; }
        if (sscanf(line, " remove_online = %d", &x) == 1) { s_remove_online = x != 0; continue; }
    }
    return 0;
}

/* settings.txt in the port folder. A missing or older file is replaced with the defaults; the
 * previous builds kept theirs in data/, so a player's cursor/cheat choices are carried over. */
static void load_settings(void)
{
    char path[300], old[300], line[160];
    FILE *f;
    int x, version = 0;

    settings_path(path, sizeof(path));
    if ((f = fopen(path, "r"))) {
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, " version = %d", &x) == 1)
                version = x;
        rewind(f);
        if (version >= SETTINGS_VERSION) {
            parse_settings_file(f);
            fclose(f);
            load_controls(path);
            LOGI("settings: loaded %s (cursor %s)", path, s_cursor_auto ? "auto" : "manual");
            return;
        }
        fclose(f);
    }
    snprintf(old, sizeof(old), "%s/settings.txt", sf_data_dir);
    if ((f = fopen(old, "r"))) {
        parse_settings_file(f);
        fclose(f);
        LOGI("settings: carried over %s", old);
    }
    controls_defaults();
    save_settings();
    LOGI("settings: wrote %s", path);
}

/* Loaded on first use: patches.c asks for the options before the first poll. */
static void ensure_settings(void)
{
    static int loaded;
    if (!loaded) {
        loaded = 1;
        load_layout();
        load_settings();
    }
}

/* --- virtual touches ------------------------------------------------------ */

/* L1 and R1 dash left and right. The game dashes on a double tap of the
 * joystick, so for four phases the stick is taken over: let go, tap, let
 * go, tap. Afterwards the stick is the player's again. */
#define DASH_PHASE_US 70000
static int s_dash_dir;          /* -1 left, 1 right, 0 none */
static uint64_t s_dash_start;

static void add_touch(sf_input *in, int id, int x, int y)
{
    if (in->touch_count < SF_MAX_TOUCH) {
        in->touch[in->touch_count].id = id;
        in->touch[in->touch_count].x = x;
        in->touch[in->touch_count].y = y;
        in->touch_count++;
    }
}

/* The joystick touch goes down at the centre and is then dragged, so the
 * game sees a press followed by motion, as from a finger. */
static void add_fight_touches(sf_input *in, int cursor_on)
{
    static int joy_down;
    int dx = in->lx, dy = in->ly, i;

    if (!sf_hud_in_fight()) {
        joy_down = 0;
        s_dash_dir = 0;
        return;
    }
    if (cursor_on) {
        /* the pad drives the cursor; only the pause button stays */
        joy_down = 0;
        s_dash_dir = 0;
        return;
    }
    if (dx * dx + dy * dy < s_deadzone * s_deadzone)
        dx = dy = 0;
    if (in->buttons & SF_BTN_LEFT)  dx = -127;
    if (in->buttons & SF_BTN_RIGHT) dx = 127;
    if (in->buttons & SF_BTN_UP)    dy = -127;
    if (in->buttons & SF_BTN_DOWN)  dy = 127;
    if (!s_dash_dir &&
        (in->buttons & ~s_prev.buttons & (s_act[A_DASH_LEFT].mask | s_act[A_DASH_RIGHT].mask))) {
        s_dash_dir = (in->buttons & ~s_prev.buttons & s_act[A_DASH_LEFT].mask) ? -1 : 1;
        s_dash_start = sf_plat_time_us();
    }
    if (s_dash_dir) {
        uint64_t phase = (sf_plat_time_us() - s_dash_start) / DASH_PHASE_US;
        if (phase < 4) {
            dx = (phase & 1) ? s_dash_dir * 127 : 0;
            dy = 0;
        } else {
            s_dash_dir = 0;
        }
    }
    if (dx || dy) {
        if (joy_down)
            add_touch(in, VPAD_ID, s_joy_x + dx * s_joy_r / 127, s_joy_y + dy * s_joy_r / 127);
        else
            add_touch(in, VPAD_ID, s_joy_x, s_joy_y);
        joy_down = 1;
    } else {
        joy_down = 0;
    }
    for (i = 0; i < V_NBUTTONS; i++)
        if (i != V_PAUSE && (in->buttons & s_act[i].mask))   /* V_PUNCH..V_MAGIC match A_PUNCH..A_MAGIC */
            add_touch(in, VPAD_ID + 1 + i, s_vbtn[i].x, s_vbtn[i].y);
}

/* --- the cursor ------------------------------------------------------------ */

static int s_cursor_on, s_cursor_init;
static float s_cx, s_cy;
static uint64_t s_cursor_t;
static int s_was_in_fight;

static void cursor_move(const sf_input *in)
{
    uint64_t now = sf_plat_time_us();
    float dt = s_cursor_t ? (float)(now - s_cursor_t) / 1e6f : 0.0f;
    float speed = (float)s_cursor_speed * (float)sf_screen_w / 640.0f;
    float vx = 0, vy = 0, fx, fy, m;

    s_cursor_t = now;
    if (dt > 0.1f)
        dt = 0.1f;
    fx = (float)in->lx / 127.0f;
    fy = (float)in->ly / 127.0f;
    m = fx * fx + fy * fy;
    if (m > 0.04f) {        /* 20% deadzone, then a gentle curve */
        float len = m > 1.0f ? 1.0f : m;
        vx = fx * (0.3f + 0.7f * len);
        vy = fy * (0.3f + 0.7f * len);
    }
    if (in->buttons & SF_BTN_LEFT)  vx -= 0.55f;
    if (in->buttons & SF_BTN_RIGHT) vx += 0.55f;
    if (in->buttons & SF_BTN_UP)    vy -= 0.55f;
    if (in->buttons & SF_BTN_DOWN)  vy += 0.55f;
    fx = (float)in->rx / 127.0f;
    fy = (float)in->ry / 127.0f;
    if (fx * fx + fy * fy > 0.04f) {   /* right stick: slow and precise */
        vx += fx * 0.3f;
        vy += fy * 0.3f;
    }
    if (in->buttons & s_act[A_CURSOR_SLOW].mask) { vx *= 0.35f; vy *= 0.35f; }
    if (in->buttons & s_act[A_CURSOR_FAST].mask) { vx *= 2.2f;  vy *= 2.2f; }
    s_cx += vx * speed * dt;
    s_cy += vy * speed * dt;
    if (s_cx < 0) s_cx = 0;
    if (s_cy < 0) s_cy = 0;
    if (s_cx > (float)(sf_screen_w - 1)) s_cx = (float)(sf_screen_w - 1);
    if (s_cy > (float)(sf_screen_h - 1)) s_cy = (float)(sf_screen_h - 1);
}

void sf_input_poll(void)
{
    sf_input in;
    int i, in_fight;
    uint32_t pressed;

    ensure_settings();
    memset(&in, 0, sizeof(in));
    sf_plat_input(&in);
    pressed = in.buttons & ~s_prev.buttons;

    if (!s_cursor_init) {
        s_cursor_init = 1;
        s_cursor_on = s_cursor_start;
        s_cx = (float)sf_screen_w / 2;
        s_cy = (float)sf_screen_h / 2;
    }

    in_fight = sf_hud_in_fight();
    if (s_cursor_auto && in_fight != s_was_in_fight) {
        s_cursor_on = !in_fight;
        LOGI("cursor %s (fight %s)", s_cursor_on ? "on" : "off", in_fight ? "started" : "ended");
    }
    s_was_in_fight = in_fight;

    if (pressed & s_act[A_CURSOR_TOGGLE].mask) {
        s_cursor_on = !s_cursor_on;
        LOGI("cursor %s", s_cursor_on ? "on" : "off");
    }
    if (in_fight && !s_cursor_on && s_cursor_auto && (pressed & s_act[A_PAUSE].mask)) {
        s_cursor_on = 1;   /* the pause menu is a menu */
        LOGI("cursor on (pause)");
        add_touch(&in, VPAD_ID + 1 + V_PAUSE, s_vbtn[V_PAUSE].x, s_vbtn[V_PAUSE].y);
    } else if (in_fight && s_cursor_on && (in.buttons & s_act[A_PAUSE].mask)) {
        add_touch(&in, VPAD_ID + 1 + V_PAUSE, s_vbtn[V_PAUSE].x, s_vbtn[V_PAUSE].y);
    } else if (in_fight && !s_cursor_on && (in.buttons & s_act[A_PAUSE].mask)) {
        add_touch(&in, VPAD_ID + 1 + V_PAUSE, s_vbtn[V_PAUSE].x, s_vbtn[V_PAUSE].y);
    }

    add_fight_touches(&in, s_cursor_on);

    if (s_cursor_on) {
        cursor_move(&in);
        /* the bottom face button is the finger; it is touch 0, which the game also reads as the mouse */
        if (in.buttons & s_act[A_CURSOR_CLICK].mask)
            add_touch(&in, 0, (int)s_cx, (int)s_cy);
        sf_plat_cursor(1, (int)s_cx, (int)s_cy);
    } else {
        s_cursor_t = 0;
        sf_plat_cursor(0, 0, 0);
    }

    /* touch releases */
    for (i = 0; i < s_prev.touch_count; i++) {
        if (find_touch(&in, s_prev.touch[i].id) < 0) {
            s3ePointerTouchEvent ev = { (uint32_t)s_prev.touch[i].id, 0,
                                        s_prev.touch[i].x, s_prev.touch[i].y };
            s3ePointerEvent bev = { 1, 0, ev.x, ev.y };
            fire(s_ptr_cb[2].fn, s_ptr_cb[2].ud, &ev);
            if (s_prev.touch[i].id == 0)
                fire(s_ptr_cb[0].fn, s_ptr_cb[0].ud, &bev);
        }
    }
    /* presses and moves */
    for (i = 0; i < in.touch_count; i++) {
        int j = find_touch(&s_prev, in.touch[i].id);
        if (j < 0) {
            s3ePointerTouchEvent ev = { (uint32_t)in.touch[i].id, 1, in.touch[i].x, in.touch[i].y };
            s3ePointerEvent bev = { 1, 1, ev.x, ev.y };
            fire(s_ptr_cb[2].fn, s_ptr_cb[2].ud, &ev);
            if (in.touch[i].id == 0)
                fire(s_ptr_cb[0].fn, s_ptr_cb[0].ud, &bev);
        } else if (s_prev.touch[j].x != in.touch[i].x || s_prev.touch[j].y != in.touch[i].y) {
            s3ePointerTouchMotionEvent ev = { (uint32_t)in.touch[i].id, in.touch[i].x, in.touch[i].y };
            s3ePointerMotionEvent mev = { ev.x, ev.y };
            fire(s_ptr_cb[3].fn, s_ptr_cb[3].ud, &ev);
            if (in.touch[i].id == 0)
                fire(s_ptr_cb[1].fn, s_ptr_cb[1].ud, &mev);
        }
    }

    s_prev = in;
}

static int32_t sf_s3ePointerRegister(uint32_t id, s3eCallback fn, void *ud)
{
    LOGI("s3ePointerRegister(%u)", (unsigned)id);
    if (id >= 4)
        return S3E_RESULT_ERROR;
    s_ptr_cb[id].fn = fn;
    s_ptr_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3ePointerUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < 4 && s_ptr_cb[id].fn == fn)
        s_ptr_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3ePointerUpdate(void) { return S3E_RESULT_SUCCESS; }

/* s3ePointerProperty (libs3e_android.so): 0 AVAILABLE = 1, 1 = 0,
 * 2/3 TYPE/STYLUS_TYPE = 2 (touch), 4 MULTI_TOUCH_AVAILABLE. */
static int32_t sf_s3ePointerGetInt(uint32_t prop)
{
    switch (prop) {
    case 0: return 1;
    case 1: return 0;
    case 2: case 3: return 2;
    case 4: return 1;
    default:
        LOGI("s3ePointerGetInt(%u) -> 0", (unsigned)prop);
        return 0;
    }
}

static int32_t sf_s3ePointerSetInt(uint32_t prop, int32_t v) { return S3E_RESULT_SUCCESS; }

static int32_t sf_s3eKeyboardRegister(uint32_t id, s3eCallback fn, void *ud)
{
    if (id >= 2)
        return S3E_RESULT_ERROR;
    s_key_cb[id].fn = fn;
    s_key_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eKeyboardUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < 2 && s_key_cb[id].fn == fn)
        s_key_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eKeyboardUpdate(void) { return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eKeyboardGetState(int32_t key) { return key >= 0 && key < 256 ? s_keys[key] : 0; }
static int32_t sf_s3eKeyboardSetInt(uint32_t prop, int32_t v) { return S3E_RESULT_SUCCESS; }

/* No motion sensor, and tilt makes no sense for a fighting game:
 * report the accelerometer as unavailable. */
static int32_t sf_s3eAccelerometerStart(void) { return S3E_RESULT_ERROR; }
static int32_t sf_s3eAccelerometerStop(void) { return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eAccelerometerGetX(void) { return 0; }
static int32_t sf_s3eAccelerometerGetY(void) { return 0; }
static int32_t sf_s3eAccelerometerGetZ(void) { return -1000; }

const sf_export sf_exports_input[] = {
    { "s3ePointerRegister", (void *)sf_s3ePointerRegister },
    { "s3ePointerUnRegister", (void *)sf_s3ePointerUnRegister },
    { "s3ePointerUpdate", (void *)sf_s3ePointerUpdate },
    { "s3ePointerGetInt", (void *)sf_s3ePointerGetInt },
    { "s3ePointerSetInt", (void *)sf_s3ePointerSetInt },
    { "s3eKeyboardRegister", (void *)sf_s3eKeyboardRegister },
    { "s3eKeyboardUnRegister", (void *)sf_s3eKeyboardUnRegister },
    { "s3eKeyboardUpdate", (void *)sf_s3eKeyboardUpdate },
    { "s3eKeyboardGetState", (void *)sf_s3eKeyboardGetState },
    { "s3eKeyboardSetInt", (void *)sf_s3eKeyboardSetInt },
    { "s3eAccelerometerStart", (void *)sf_s3eAccelerometerStart },
    { "s3eAccelerometerStop", (void *)sf_s3eAccelerometerStop },
    { "s3eAccelerometerGetX", (void *)sf_s3eAccelerometerGetX },
    { "s3eAccelerometerGetY", (void *)sf_s3eAccelerometerGetY },
    { "s3eAccelerometerGetZ", (void *)sf_s3eAccelerometerGetZ },
    { NULL, NULL }
};
