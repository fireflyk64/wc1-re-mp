/* What Wing Commander II's network files share: wc1-re-mp's streams, rooms
 * and wire helpers (net/net_internal.h, built with these messages), and
 * what WC2's game has otherwise than WC1's. */
#ifndef WC2_MP_INTERNAL_H
#define WC2_MP_INTERNAL_H

#include "net/net_internal.h"

/* The autopilot's fly-by: the camera view WC2 gives it (auto.c), 90 frames
 * of its own. */
#undef NET_FLYBY_VIEW
#define NET_FLYBY_VIEW 13

/* A ship's guns: g_aShipWeapons' count byte and sixteen of ten bytes. */
#undef NET_GUN_SLOTS
#define NET_GUN_SLOTS 16

#endif /* WC2_MP_INTERNAL_H */
