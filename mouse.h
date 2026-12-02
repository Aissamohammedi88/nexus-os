/*
 * FreaxOS 2026 - baremetal/mouse.h
 * Souris PS/2 par polling / PS/2 mouse by polling.
 */
#ifndef FREAX_BAREMETAL_MOUSE_H
#define FREAX_BAREMETAL_MOUSE_H

/* active l'auxiliaire + le rapport de données / enable aux + reporting */
void mouse_init(void);

/* lit les paquets disponibles et met à jour l'état / drain available packets */
void mouse_poll(void);

int mouse_x(void);
int mouse_y(void);
int mouse_left(void);            /* 1 tant que pressé / while held      */
int mouse_pressed_edge(void);    /* 1 une fois au press / once per press */

#endif /* FREAX_BAREMETAL_MOUSE_H */
