/* The room's lobby in the browser, where dosbox3d's page is the lobby: its
 * roster, chat, mission and start, and the public lobby. The game only joins
 * the room the page is in (web/wclobby.js takes the page's connection) and
 * leaves the rest to the page; net/lobby.c is the native game's lobby. */
#include "net/lobby.h"
#include "net/net_internal.h"

#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "wclobby.h"

static wclobby_t *pNetLobbyRoom;
static char szNetLobbyError[256];

static void NetLobbyLog(int level, const char *msg)
{
    SdlNetLog(level + 1, "lobby: %s", msg);
}

int SdlNetLobbyAvailable(void)
{
    return 1;
}

int SdlNetLobbyJoin(const char *room, const char *name)
{
    wclobby_options_t options;
    const char *server = getenv("WCLOBBY");
    const char *relay = getenv("WCLOBBY_RELAY");
    const char *seats = getenv("WCPLAYERS");

    (void)name;
    if (pNetLobbyRoom != NULL)
        return 1;
    memset(&options, 0, sizeof(options));
    options.server = server != NULL && *server != '\0' ? server : "https://pqrstuvw.xyz/lobbylink";
    options.code = room;
    options.create_max_players = (uint16_t)(seats != NULL && atoi(seats) >= 2 ? atoi(seats) : 2);
    options.force_relay = relay != NULL && *relay != '\0' && *relay != '0';
    wclobby_set_logger(NetLobbyLog);
    szNetLobbyError[0] = '\0';
    pNetLobbyRoom = wclobby_connect(&options, szNetLobbyError, sizeof(szNetLobbyError));
    if (pNetLobbyRoom == NULL) {
        SdlNetLog(0, "cannot join room %s: %s", room, szNetLobbyError);
        return 0;
    }
    return 1;
}

const char *SdlNetLobbyError(void)
{
    return szNetLobbyError;
}

int SdlNetLobbyJoined(void)
{
    return pNetLobbyRoom != NULL;
}

int SdlNetLobbyIsHost(void)
{
    return pNetLobbyRoom != NULL && wclobby_self_id(pNetLobbyRoom) == 0;
}

void SdlNetLobbyLeave(void)
{
    if (pNetLobbyRoom == NULL)
        return;
    wclobby_close(pNetLobbyRoom);
    pNetLobbyRoom = NULL;
}

void *SdlNetLobbyRoom(void)
{
    return pNetLobbyRoom;
}

/* The page's. */

void SdlNetLobbyPoll(void)
{
}

int SdlNetLobbySeats(SdlNetLobbySeat *seats, int max)
{
    (void)seats;
    (void)max;
    return 0;
}

int SdlNetLobbyTakeLine(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

void SdlNetLobbySay(const char *text)
{
    (void)text;
}

void SdlNetLobbySetMission(int series, int mission)
{
    (void)series;
    (void)mission;
}

void SdlNetLobbyStart(void)
{
}

int SdlNetLobbyStarted(int *series, int *mission)
{
    (void)series;
    (void)mission;
    return 0;
}

const char *SdlNetLobbyStartedGame(void)
{
    return "";
}

void SdlNetLobbySetFlying(int flying)
{
    (void)flying;
}

void SdlNetLobbyNewCode(char *code, size_t size)
{
    SDL_snprintf(code, size, NET_LOBBY_TAG_FORMAT "-%04d", NET_LOBBY_TAG_ARGUMENT (int)(SDL_GetTicks() % 10000));
}

int SdlNetHallEnter(const char *name)
{
    (void)name;
    return 0;
}

const char *SdlNetHallError(void)
{
    return "the page has the public lobby";
}

int SdlNetHallIn(void)
{
    return 0;
}

void SdlNetHallLeave(void)
{
}

int SdlNetHallPilots(void)
{
    return 0;
}

int SdlNetHallSay(const char *text)
{
    (void)text;
    return SDL_NET_HALL_OUT;
}

int SdlNetHallTakeLine(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

int SdlNetHallAdvertise(void)
{
    return SDL_NET_HALL_OUT;
}

void SdlNetHallPoll(void)
{
}

void SdlNetHallAskRooms(void)
{
}

int SdlNetHallTakeRoom(char *code, size_t size, int *freeSeats)
{
    (void)code;
    (void)size;
    (void)freeSeats;
    return -1;
}

/* The page settles the password in the room (its hello's "pw") and gives
 * the game WCPASSWORD; the game's links check it as the native game's do. */
void SdlNetLobbySetPassword(const char *password)
{
    (void)password;
}

int SdlNetLobbyHostPassword(void)
{
    return -1;
}

int SdlNetLobbyTakeRefusal(void)
{
    return 0;
}

int SdlNetLobbyWaitForHost(int timeoutMs)
{
    (void)timeoutMs;
    return 1;
}
