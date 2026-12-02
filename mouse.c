/*
 * FreaxOS 2026 - baremetal/mouse.c
 * Souris PS/2 par polling (sans IRQ) / PS/2 mouse by polling (no IRQ).
 *
 * FR : IRQ12 reste masqué par le PIC : on lit les octets souris directement
 *      dans le tampon du contrôleur 8042 (statut 0x64, données 0x60, bit 5 =
 *      octet AUX). Les paquets font 3 octets (flags, dx, dy) ; le bit 3 du
 *      premier octet sert de resynchronisation. dy PS/2 est inversé par
 *      rapport à l'écran.
 * EN : IRQ12 stays masked by the PIC: mouse bytes are read straight from the
 *      8042 buffer (status 0x64, data 0x60, bit 5 = AUX byte). Packets are 3
 *      bytes (flags, dx, dy); bit 3 of the first byte resyncs the stream.
 *      PS/2 dy is inverted relative to the screen.
 */
#include "freax/types.h"
#include "freax/hal.h"
#include "i386.h"
#include "mouse.h"
#include "splash.h"

static int mx = SPL_W / 2, my = SPL_H / 2;
static int cur_left, press_edge, prev_left;

/* écrit un octet au device AUX / write one byte to the AUX device */
static void aux_write(u8 b)
{
    for (int i = 0; i < 10000 && (inb(0x64) & 2); i++)
        ;                                /* IBF plein : attendre / wait */
    outb(0x64, 0xD4);
    for (int i = 0; i < 10000 && (inb(0x64) & 2); i++)
        ;
    outb(0x60, b);
}

/* ACK 0xFA avec timeout (ticks HAL) / ACK 0xFA with HAL-tick timeout */
static int wait_ack(void)
{
    u32 t0 = g_hal->ticks();
    for (;;) {
        if (inb(0x64) & 1) {
            u8 v = inb(0x60);
            if (v == 0xFA)
                return 0;                /* ACK / acknowledged */
        }
        if (g_hal->ticks() - t0 >= 20)
            return -1;
    }
}

void mouse_init(void)
{
    for (int i = 0; i < 10000 && (inb(0x64) & 2); i++)
        ;
    outb(0x64, 0xA8);                    /* active port aux / enable aux */
    aux_write(0xF6);                     /* valeurs par défaut / defaults */
    wait_ack();
    aux_write(0xF4);                     /* rapport de données / reporting */
    wait_ack();
}

void mouse_poll(void)
{
    static u8 pkt[3];
    static int idx;

    for (int guard = 0; guard < 64; guard++) {
        u8 st = inb(0x64);
        if (!(st & 1))
            break;                       /* tampon vide / nothing to read */
        if (!(st & 0x20)) {              /* octet clavier résiduel / stray kb */
            (void)inb(0x60);
            continue;
        }
        u8 b = inb(0x60);
        if (!(b & 8)) {                  /* bit de synchro absent / resync */
            idx = 0;
            continue;
        }
        pkt[idx++] = b;
        if (idx < 3)
            continue;
        idx = 0;
        if (pkt[0] & 0xC0)
            continue;                    /* overflow : paquet perdu / skip */

        mx += (int)(signed char)pkt[1];
        my -= (int)(signed char)pkt[2];  /* dy PS/2 inversé / inverted dy */
        if (mx < 0)          mx = 0;
        if (mx > SPL_W - 1)  mx = SPL_W - 1;
        if (my < 0)          my = 0;
        if (my > SPL_H - 1)  my = SPL_H - 1;
        cur_left = pkt[0] & 1;
    }
    press_edge = cur_left && !prev_left;
    prev_left = cur_left;
}

int mouse_x(void)   { return mx; }
int mouse_y(void)   { return my; }
int mouse_left(void){ return cur_left; }
int mouse_pressed_edge(void) { return press_edge; }
