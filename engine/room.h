/* room.h - enhanced audio's surroundings (engine/room.c): how enclosed the camera is, for the
 * output's reverb (port_SndRoom), measured from the world the game draws.
 *
 * engine/ is compiled into each game with the game's own calling convention (cmake/scalefx.cmake),
 * as it reads the game's memory; these functions and the callbacks take that convention.
 *
 * The game gives its world each tick: its sectors (SCLFX's WorldSector: the mesh groups at 0x50 and
 * 0x54 and the display list at 0x60 and 0x64, the same in Hydro Thunder and Offroad Thunder), the
 * world mesh the groups' faces index (its vertex count at 0x14, the vertices at 0x38), the sector
 * the camera is in, and the points a sector is measured from.
 */
#ifndef ENGINE_ROOM_H
#define ENGINE_ROOM_H

#include <stdio.h>

#define PORT_ROOM_MAX_SAMPLES 8

typedef struct PortRoomWorld {
    const char *sectors;     /* the game's WorldSector array; NULL: no track (open) */
    unsigned int count;
    unsigned int size;       /* each sector's size in bytes */
    const void *mesh;        /* the world mesh */
    const char *camera;      /* the camera's sector, or NULL (open) */
    /* the points sector is measured from, in the world (+y up): at most PORT_ROOM_MAX_SAMPLES,
       returned how many */
    int (*samples)(const char *sector, float o[][3]);
    /* --room-log: the end of a tick's line for the camera's sector (NULL: nothing) */
    void (*logTail)(FILE *f, const char *sector);
} PortRoomWorld;

/* For a game's samples: the lowest surface of sector's own mesh groups straight below (x, z), the
   ground under whatever roof is over it, into *y; if they have none there, the first of the sectors
   drawn from it that has; 0 if none has. */
int port_RoomGround(const void *worldMesh, const char *sector, float x, float z, float *y);

/* Once a tick, enhanced audio only: measures the camera's sector the first time it is in it
   (each sector once a track), approaches its enclosure and distance with a 0.4 s time constant
   at 30 ticks a second, and passes them to port_SndRoom. */
void port_RoomTick(const PortRoomWorld *w);

#endif
