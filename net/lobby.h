/* A lobbylink room before and around the game, as dosbox3d's page has one:
 * who is in it, a chat, and the host's word to fly. The page's own lobby
 * messages carry it, so browser players and port players share it. */
#ifndef SDL_PORT_NET_LOBBY_H
#define SDL_PORT_NET_LOBBY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDL_NET_LOBBY_SEATS 8

/* The game's names on the pages: the tag of its room codes ("WC1-4821")
 * and its id in a room ("wc1"), as text, and as a printf format with its
 * arguments. WC1's are these; a port of another game builds lobby.c with
 * NET_LOBBY_NAMES_H, a header giving its own (wc2/lobby_names.h). */
#ifdef NET_LOBBY_NAMES_H
#include NET_LOBBY_NAMES_H
#else
#define NET_LOBBY_TAG "WC1"
#define NET_LOBBY_TAG_FORMAT "WC1"
#define NET_LOBBY_TAG_ARGUMENT
#define NET_LOBBY_ID "wc1"
#define NET_LOBBY_ID_FORMAT "wc1"
#define NET_LOBBY_ID_ARGUMENT
#endif

typedef struct SdlNetLobbySeat {
    int present;
    int self;
    int flying;
    char name[32];
} SdlNetLobbySeat;

/* 1 when this build has rooms. */
int SdlNetLobbyAvailable(void);
/* Joins the room (blocking for the lobby server's answer); 0 with
 * SdlNetLobbyError's reason. The room stays joined until the program ends
 * or SdlNetLobbyLeave. */
int SdlNetLobbyJoin(const char *room, const char *name);
const char *SdlNetLobbyError(void);
int SdlNetLobbyJoined(void);
int SdlNetLobbyIsHost(void);
void SdlNetLobbyLeave(void);
/* The password this pilot's game flies with, for the room joined next and
 * the one joined now (its hello says it has one); "" for none. Unset, a
 * join takes WCPASSWORD. */
void SdlNetLobbySetPassword(const char *password);
/* A guest: whether the host's game has a password, as its hello said: 1,
 * 0, or -1 before it has said (or for the host). A guest flies with a host
 * that has none without its own. */
int SdlNetLobbyHostPassword(void);
/* 1, once, when the host has turned this guest away for its password: the
 * reason is SdlNetLobbyError's. Whoever holds the room leaves it then
 * (SdlNetLobbyLeave), its own links in it closed first. */
int SdlNetLobbyTakeRefusal(void);
/* A guest whose game has a password, before it links with the host: waits
 * (polling the room, at most timeoutMs) for the host's hello, which says
 * whether the host has one (SdlNetLobbyHostPassword). 0 when the host has
 * turned us away. Without a password it returns at once. */
int SdlNetLobbyWaitForHost(int timeoutMs);
/* Reads the room's lobby messages and says hello to newcomers. */
void SdlNetLobbyPoll(void);
/* The room's seats, as many as the room has (at most max). */
int SdlNetLobbySeats(SdlNetLobbySeat *seats, int max);
/* The next line for the room's chat window: chat and arrivals. */
int SdlNetLobbyTakeLine(char *line, size_t size);
void SdlNetLobbySay(const char *text);
/* The host's mission: series from 1 and mission from 0, or series 0 for the
 * campaign from the barracks. */
void SdlNetLobbySetMission(int series, int mission);
/* The host: tells the room its game is starting. */
void SdlNetLobbyStart(void);
/* A guest: 1 once the host started, with its mission (series 0: from the
 * barracks). */
int SdlNetLobbyStarted(int *series, int *mission);
/* A guest: the game the host's start named, its id in a room ("wc1",
 * "wc2so1"), or "" before the start or when it named none. */
const char *SdlNetLobbyStartedGame(void);
void SdlNetLobbySetFlying(int flying);
/* A room code the browser pages show as a link: "WC1-" and four digits. */
void SdlNetLobbyNewCode(char *code, size_t size);

/* The pages' public lobby, where pilots who do not know each other meet:
 * its chat, the room advertised, and "Join open game". */
#define SDL_NET_HALL_SENT 0
#define SDL_NET_HALL_OUT (-1)
#define SDL_NET_HALL_WAIT (-2)
#define SDL_NET_HALL_RULES (-3)
#define SDL_NET_HALL_NO_ROOM (-4)
/* Blocks until in; 0 with SdlNetHallError's reason. */
int SdlNetHallEnter(const char *name);
const char *SdlNetHallError(void);
int SdlNetHallIn(void);
void SdlNetHallLeave(void);
int SdlNetHallPilots(void);
/* A line in the lobby: SDL_NET_HALL_SENT, or why not. */
int SdlNetHallSay(const char *text);
int SdlNetHallTakeLine(char *line, size_t size);
/* Says this pilot's room, its mission and its free seats. */
int SdlNetHallAdvertise(void);
/* Keeps the room offered to those who look for an open game. */
void SdlNetHallPoll(void);
void SdlNetHallAskRooms(void);
/* An open WC1 room: 1 with one, 0 while answers may come, -1 when over. */
int SdlNetHallTakeRoom(char *code, size_t size, int *freeSeats);

#ifdef __cplusplus
}
#endif

#endif /* SDL_PORT_NET_LOBBY_H */
