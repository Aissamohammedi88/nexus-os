/*
 * FreaxOS 2026 - baremetal/bm_desktop.c
 * Bureau « Liquid Glass » interactif dans la VM / interactive desktop in the VM.
 *
 * FR : tâche init du noyau bare-metal. Le splash maintient le VGA en mode 13h
 *      (320x200, palette DAC partagée) et cette tâche dessine le bureau :
 *      fond aurora, desklet horloge + mémoire (via /proc/meminfo réel),
 *      fenêtre Terminal déplaçable à la souris qui exécute le VRAI shell
 *      freaxsh (sortie capturée dans la fenêtre), launcher en panneau,
 *      barre des tâches, curseur souris PS/2 (polling). Le clavier tape dans
 *      le Terminal ; « halt » ou le bouton « fin » arrête proprement.
 * EN : bare-metal kernel init task. The splash keeps VGA in mode 13h and this
 *      task draws the desktop: aurora wallpaper, clock + memory desklet
 *      (real /proc/meminfo), a mouse-draggable Terminal window running the
 *      REAL freaxsh shell (output captured into the window), a launcher
 *      panel, taskbar and a polled PS/2 mouse cursor. "halt" or the "fin"
 *      button shuts down cleanly.
 */
#include "freax/types.h"
#include "freax/hal.h"
#include "freax/shell.h"
#include "freax/printk.h"
#include "freax/vfs.h"
#include "freax/sched.h"
#include "splash.h"
#include "mouse.h"

#define TASKBAR_Y (SPL_H - 16)
#define TITLE_H   16
#define TERM_COLS 30
#define TERM_ROWS 7

/* fenêtre terminal / terminal window */
static struct {
    int open, x, y, w, h;
} win_term = { 1, 14, 26, 290, 136 };

static int launcher_open;
static int info_open;

/* anneau de lignes du terminal / terminal line ring */
static char rows[TERM_ROWS][TERM_COLS + 1];
static int  row_head;
static char term_input[TERM_COLS - 10];      /* place pour le prompt / room */
static int  ilen;

/* capture console pour shell_exec_line / console capture */
static char cmdout[2048];

/* ------------------------------------------------------------------ */
/* terminal : annneau + exécution / ring + execution                    */
/* ------------------------------------------------------------------ */

static void push_line(const char *s)
{
    char cell[TERM_COLS + 1];
    int n = 0;
    for (int i = 0; s[i] && n < TERM_COLS; i++) {
        char c = s[i];
        if (c == '\x1b' && s[i + 1] == '[') {       /* codes ANSI : sautés */
            i += 2;
            while (s[i] && (s[i] < '@' || s[i] > '~'))
                i++;
            continue;
        }
        if (c == '\r')
            continue;
        cell[n++] = c;
    }
    cell[n] = '\0';
    for (int i = 0; i < TERM_COLS; i++)
        rows[row_head][i] = (i < n) ? cell[i] : '\0';
    rows[row_head][TERM_COLS] = '\0';
    row_head = (row_head + 1) % TERM_ROWS;
}

static void run_command(void)
{
    char line[64];
    int n = freax_snprintf(line, (int)sizeof line, "freax:/> %s", term_input);
    (void)n;
    push_line(line);

    console_set_capture(cmdout, (int)sizeof cmdout - 1);
    shell_exec_line(term_input);
    console_set_capture(NULL, 0);

    const char *p = cmdout;
    while (*p) {
        const char *nl = p;
        while (*nl && *nl != '\n')
            nl++;
        {
            char one[TERM_COLS + 2];
            int m = 0;
            for (const char *q = p; q < nl && m < TERM_COLS; q++)
                one[m++] = *q;
            one[m] = '\0';
            push_line(one);
        }
        p = *nl ? nl + 1 : nl;
    }
    ilen = 0;
    term_input[0] = '\0';
}

static void handle_keyboard(void)
{
    int c;
    while ((c = console_trygetc()) != -1) {
        if (c == '\n') {
            run_command();
            return;                          /* reste au prochain tour */
        }
        if (c == '\b') {
            if (ilen > 0)
                term_input[--ilen] = '\0';
            continue;
        }
        if (c >= 32 && c < 127 && ilen < (int)sizeof term_input - 1) {
            term_input[ilen++] = (char)c;
            term_input[ilen] = '\0';
        }
    }
}

/* ------------------------------------------------------------------ */
/* mémoire réelle via /proc/meminfo / real memory via /proc/meminfo     */
/* ------------------------------------------------------------------ */

static int mem_pct(void)
{
    struct vnode *v = vfs_resolve("/proc/meminfo");
    if (!v)
        return 0;
    char mem[256];
    u32 pos = 0;
    int n = vfs_read(v, mem, (u32)sizeof mem - 1, &pos);
    if (n < 0)
        n = 0;
    mem[n] = '\0';
    u32 used = 0, total = 1;
    for (char *l = mem; l && *l; ) {
        char *nl = l;
        while (*nl && *nl != '\n')
            nl++;
        int isu = 0, ist = 0;
        const char *hu = "HeapUsed", *ht = "HeapTotal";
        {                                  /* strncmp manuel léger / light */
            int k = 0;
            while (hu[k] && l[k] == hu[k]) k++;
            isu = hu[k] == '\0';
            k = 0;
            while (ht[k] && l[k] == ht[k]) k++;
            ist = ht[k] == '\0';
        }
        if (isu || ist) {
            char *cl = l;
            while (*cl && *cl != ':')
                cl++;
            if (*cl == ':') {
                u32 val = 0;
                char *d = cl + 1;
                while (*d == ' ')
                    d++;
                while (*d >= '0' && *d <= '9') {
                    val = val * 10 + (u32)(*d - '0');
                    d++;
                }
                if (isu)
                    used = val;
                else
                    total = val;
            }
        }
        l = *nl ? nl + 1 : NULL;
    }
    if (total < 1)
        total = 1;
    return (int)(used * 100 / total);
}

/* ------------------------------------------------------------------ */
/* entrées souris / mouse input                                         */
/* ------------------------------------------------------------------ */

static int in_box(int mx, int my, int x, int y, int w, int h)
{
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static void handle_input(void)
{
    int mx = mouse_x(), my = mouse_y();
    int press = mouse_pressed_edge(), held = mouse_left();
    static int drag, drag_dx, drag_dy;

    if (drag) {
        if (held) {
            win_term.x = mx - drag_dx;
            win_term.y = my - drag_dy;
            if (win_term.x < -win_term.w + 50) win_term.x = -win_term.w + 50;
            if (win_term.x > SPL_W - 40)       win_term.x = SPL_W - 40;
            if (win_term.y < 0)                win_term.y = 0;
            if (win_term.y > TASKBAR_Y - win_term.h)
                win_term.y = TASKBAR_Y - win_term.h;
            return;
        }
        drag = 0;
    }
    if (!press)
        return;

    if (my >= TASKBAR_Y) {                   /* barre des tâches / taskbar */
        if (mx >= 282)                       /* bouton fin / quit */
            sched_shutdown();
        else if (mx >= 26 && mx <= 104)
            win_term.open = !win_term.open;
        else if (mx <= 22)
            launcher_open = !launcher_open;
        return;
    }
    if (launcher_open) {                     /* panneau apps / launcher panel */
        if (in_box(mx, my, 6, 44, 308, 112)) {
            int idx = (my - 66) / 18;
            launcher_open = 0;
            info_open = 0;
            if (idx == 0)
                win_term.open = 1;
            else if (idx >= 0 && idx < 5)
                info_open = 1;
            return;
        }
        launcher_open = 0;                   /* dehors : ferme / closes */
        return;
    }
    if (info_open) {                         /* fenêtre info / info window */
        if (in_box(mx, my, 20, 60, 280, 70))
            info_open = 0;
        return;
    }
    if (win_term.open &&
        in_box(mx, my, win_term.x, win_term.y, win_term.w, win_term.h)) {
        if (my < win_term.y + TITLE_H) {     /* barre de titre / titlebar */
            if (mx >= win_term.x + win_term.w - 14) {
                win_term.open = 0;           /* bouton x / close */
                return;
            }
            drag = 1;
            drag_dx = mx - win_term.x;
            drag_dy = my - win_term.y;
        }
    }
}

/* ------------------------------------------------------------------ */
/* dessin / drawing                                                     */
/* ------------------------------------------------------------------ */

static void draw_wall(void)
{
    for (int y = 0; y < SPL_H; y++) {
        int c = y < 60 ? C_BG0 : (y < 110 ? C_BG1 : (y < 160 ? C_BG2 : C_BG3));
        spl_hline(0, SPL_W - 1, y, c);
    }
    for (int y = 0; y < SPL_H; y += 7) {
        int off = (y / 7) % 5;
        spl_hline(off * 4, off * 4 + 210, y, C_BAND);
    }
    for (int i = 0; i < 50; i++) {
        int x = (i * 71 + 23) % SPL_W;
        int y = (i * 37 + 11) % 170;
        spl_px(x, y, i % 3 ? C_BG2 : C_WHITE);
    }
}

static void draw_desklet(u32 ticks)
{
    u32 secs = ticks / 100;
    char t[12];
    int n = freax_snprintf(t, sizeof t, "%02u:%02u:%02u", secs / 3600,
                           (secs / 60) % 60, secs % 60);
    (void)n;
    spl_rect(244, 4, 318, 38, C_BAR);
    spl_hline(244, 318, 4, C_BARHI);
    spl_hline(244, 318, 38, C_BARHI);
    spl_text(248, 8, t, C_WHITE, 1);
    int pct = mem_pct();
    spl_rect(248, 28, 288, 33, C_BARHI);
    if (pct > 0) {
        int w = (288 - 248) * pct / 100;
        spl_rect(248, 28, 248 + w, 33, C_ACCENT);
    }
    spl_text(292, 28, "mem", C_DIM, 1);
}

static void icon_glyph(int idx, int x, int y)
{
    switch (idx) {
    case 0:                                      /* terminal */
        spl_rect(x, y, x + 13, y + 11, C_TUX);
        spl_hline(x + 2, x + 4, y + 4, C_ACCENT);
        spl_px(x + 5, y + 5, C_ACCENT);
        spl_hline(x + 2, x + 5, y + 6, C_ACCENT);
        spl_hline(x + 3, x + 9, y + 9, C_ACCENT);
        break;
    case 1:                                      /* fichiers */
        spl_hline(x, x + 6, y + 2, C_ORANGE);
        spl_rect(x, y + 3, x + 13, y + 11, C_ORANGE);
        spl_hline(x + 2, x + 11, y + 6, C_BELLY);
        break;
    case 2:                                      /* navigateur */
        spl_rect(x, y, x + 13, y + 11, C_BARHI);
        spl_hline(x + 1, x + 12, y + 5, C_WHITE);
        for (int yy = y + 1; yy <= y + 10; yy++)
            spl_px(x + 7, yy, C_WHITE);
        spl_px(x + 5, y + 4, C_ACCENT);
        spl_px(x + 6, y + 4, C_ACCENT);
        break;
    case 3:                                      /* boutique */
        spl_hline(x + 3, x + 10, y + 2, C_WHITE);
        spl_rect(x + 1, y + 4, x + 12, y + 11, C_BARHI);
        spl_px(x + 6, y + 7, C_ACCENT);
        spl_px(x + 7, y + 7, C_ACCENT);
        spl_px(x + 6, y + 8, C_ACCENT);
        spl_px(x + 7, y + 8, C_ACCENT);
        break;
    default:                                     /* réglages */
        spl_rect(x + 2, y + 1, x + 11, y + 10, C_BARHI);
        spl_rect(x + 5, y + 4, x + 8, y + 7, C_ACCENT);
        spl_px(x + 6, y + 2, C_WHITE);
        spl_px(x + 6, y + 10, C_WHITE);
        break;
    }
}

static const char *APPS[5] = { "Terminal", "Fichiers", "Navigateur",
                               "Boutique", "Reglages" };

static void draw_launcher(void)
{
    if (!launcher_open)
        return;
    spl_rect(6, 44, 314, 156, C_BAR);
    spl_hline(6, 314, 44, C_BARHI);
    spl_hline(6, 314, 156, C_BARHI);
    spl_text(14, 47, "Applications", C_WHITE, 1);
    int mx = mouse_x(), my = mouse_y();
    for (int i = 0; i < 5; i++) {
        int ry = 66 + i * 18;
        if (my >= ry - 2 && my < ry + 14 && mx >= 6 && mx < 314)
            spl_rect(10, ry - 2, 310, ry + 14, C_BARHI);
        icon_glyph(i, 16, ry + 1);
        spl_text(36, ry, APPS[i], C_WHITE, 1);
    }
}

static void draw_info(void)
{
    if (!info_open)
        return;
    spl_rect(20, 60, 300, 130, C_BG1);
    spl_hline(20, 300, 60, C_BARHI);
    spl_hline(20, 300, 130, C_BARHI);
    spl_text(28, 62, "Info", C_ACCENT, 1);
    spl_text(28, 82, "Version hote : apps completes", C_WHITE, 1);
    spl_text(28, 98, "Ici (VM) : Terminal freaxsh.", C_WHITE, 1);
    spl_text(28, 114, "clic pour fermer", C_DIM, 1);
}

static void draw_terminal(void)
{
    if (!win_term.open)
        return;
    int x = win_term.x, y = win_term.y, w = win_term.w, h = win_term.h;
    /* corps / body */
    spl_rect(x, y + TITLE_H, x + w - 1, y + h - 1, C_BG0);
    spl_hline(x, x + w - 1, y + TITLE_H, C_BARHI);
    spl_hline(x, x + w - 1, y + h - 1, C_BARHI);
    /* barre de titre / title bar */
    spl_rect(x, y, x + w - 1, y + TITLE_H - 1, C_BAR);
    spl_hline(x, x + w - 1, y, C_BARHI);
    spl_text(x + 4, y + 1, "Terminal", C_WHITE, 1);
    spl_text(x + w - 12, y + 1, "x", C_ORANGE, 1);
    /* lignes / lines */
    for (int i = 0; i < TERM_ROWS - 1; i++) {
        int idx = (row_head + i) % TERM_ROWS;
        spl_text(x + 4, y + TITLE_H + 2 + i * 16, rows[idx], C_DIM, 1);
    }
    /* ligne d'entrée / input line */
    int ly = y + TITLE_H + 2 + (TERM_ROWS - 1) * 16;
    spl_text(x + 4, ly, "freax:/> ", C_ACCENT, 1);
    spl_text(x + 4 + 9 * 9, ly, term_input, C_WHITE, 1);
    spl_text(x + 4 + 9 * 9 + 9 * ilen, ly, "_", C_WHITE, 1);
}

static void draw_taskbar(void)
{
    spl_rect(0, TASKBAR_Y, SPL_W - 1, SPL_H - 1, C_BAR);
    spl_hline(0, SPL_W - 1, TASKBAR_Y, C_BARHI);
    /* bouton launcher / launcher button */
    spl_rect(4, TASKBAR_Y + 2, 22, SPL_H - 3, C_BARHI);
    for (int i = 0; i < 3; i++)
        spl_hline(7, 19, TASKBAR_Y + 5 + i * 4, C_ACCENT);
    /* bouton terminal / terminal button */
    spl_rect(26, TASKBAR_Y + 2, 104, SPL_H - 3,
             win_term.open ? C_BARHI : C_BAR);
    spl_text(30, TASKBAR_Y + 1, "Terminal", C_WHITE, 1);
    /* bouton fin / quit button */
    spl_rect(282, TASKBAR_Y + 2, 316, SPL_H - 3, C_BARHI);
    spl_text(288, TASKBAR_Y + 1, "fin", C_ORANGE, 1);
}

static void draw_cursor(void)
{
    int mx = mouse_x(), my = mouse_y();
    for (int y = 0; y < 12; y++) {
        int len = (y < 8) ? y + 1 : 3 - (y - 8) / 2;
        if (len < 1)
            len = 1;
        spl_hline(mx, mx + len - 1, my + y, C_WHITE);
    }
    for (int y = 0; y < 12; y++) {           /* ombre / outline */
        int len = (y < 8) ? y + 1 : 3 - (y - 8) / 2;
        if (len < 1)
            len = 1;
        spl_px(mx + len, my + y, C_TUX);
    }
}

/* ------------------------------------------------------------------ */
/* tâche bureau / desktop task (init du noyau bare-metal)               */
/* ------------------------------------------------------------------ */

void bm_desktop_task(void)
{
    mouse_init();
    push_line("freaxsh dans la VM - Terminal reel.");
    push_line("Tapez help. halt quitte proprement.");

    u32 last = g_hal->ticks();
    for (;;) {
        mouse_poll();
        handle_keyboard();
        if (sched_shutting_down())
            task_exit(0);
        handle_input();
        draw_wall();
        draw_desklet(g_hal->ticks());
        draw_terminal();
        draw_launcher();
        draw_info();
        draw_taskbar();
        draw_cursor();
        while (g_hal->ticks() - last < 2)    /* ~50 fps / ~50 fps */
            g_hal->idle();
        last = g_hal->ticks();
    }
}
