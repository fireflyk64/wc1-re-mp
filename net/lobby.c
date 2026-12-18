/* The room's lobby, in the words dosbox3d's page uses between its pages
 * ("WCL\1" and a JSON object): a hello with the pilot's name and, from the
 * host, the mission; chat lines; and the host's start, on which a guest's
 * page starts its game. The room joined here is the one the session plays in.
 *
 * A game's password is settled here, before anyone flies: a hello says
 * whether the pilot's game has one ("pw"), never which. A guest whose game
 * has one says it to the host alone, and only to a host whose hello says it
 * has one too ({"t":"pw","p":...}, as the game's own link would at flight).
 * A host with a password answers a guest that has another, or none,
 * {"t":"password","ok":false}; that guest leaves the room and says why. A
 * host with none turns nobody away, and a guest flies with it without its
 * own (SdlNetLobbyHostPassword), so whatever it typed lets it in: a guest
 * whose game has one waits for the host's hello before its link
 * (SdlNetLobbyWaitForHost). With no password, nothing more is said than
 * before: the hellos, without "pw". The room
 * is left by whoever holds it (SdlNetLobbyTakeRefusal): the launcher, or
 * the session, which closes its links in it first. */
#include "net/lobby.h"
#include "net/net_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#ifdef SDL_NET_LOBBY
#include "wclobby.h"
#endif

#define NET_LOBBY_LINES 64
#define NET_LOBBY_LINE 160

static char szNetLobbyError[256];
static char szNetLobbyName[32];
static SdlNetLobbySeat astNetLobbySeats[SDL_NET_LOBBY_SEATS];
static int abNetLobbyUp[SDL_NET_LOBBY_SEATS];
static uint32_t anNetLobbyGen[SDL_NET_LOBBY_SEATS];
static char aszNetLobbyLines[NET_LOBBY_LINES][NET_LOBBY_LINE];
static int nNetLobbyLineHead;
static int nNetLobbyLineCount;
static int nNetLobbySeries;
static int nNetLobbyMission;
static int bNetLobbyStarted;
static int bNetLobbyStartSent;
/* The game the host's start names ("wc2so1"), "" before it or without one. */
static char szNetLobbyStartedGame[32];
static int bNetLobbyFlying;
static char szNetLobbyRoom[80];
/* The password this pilot's game flies with; whether one was set for the
 * room (SdlNetLobbySetPassword) rather than read from WCPASSWORD at the
 * join; and the host's hello's word: -1 unheard, 0 none, 1 one. */
static char szNetLobbyPassword[NET_PASSWORD_MOST + 1];
static int bNetLobbyPasswordSet;
static int nNetLobbyHostPassword = -1;
static int bNetLobbyRefused;
static char szNetHallError[256];

#ifdef SDL_NET_LOBBY
static wclobby_t *pNetLobbyRoom;
static int nNetLobbySelf = -1;
static int nNetLobbySize;
#endif

static void NetLobbyLine(const char *format, ...)
{
    va_list args;
    char *line;

    if (nNetLobbyLineCount == NET_LOBBY_LINES) {
        nNetLobbyLineHead = (nNetLobbyLineHead + 1) % NET_LOBBY_LINES;
        nNetLobbyLineCount--;
    }
    line = aszNetLobbyLines[(nNetLobbyLineHead + nNetLobbyLineCount) % NET_LOBBY_LINES];
    va_start(args, format);
    SDL_vsnprintf(line, NET_LOBBY_LINE, format, args);
    va_end(args);
    nNetLobbyLineCount++;
    SdlNetLog(1, "room: %s", line);
}

int SdlNetLobbyTakeLine(char *line, size_t size)
{
    if (nNetLobbyLineCount == 0)
        return 0;
    SDL_strlcpy(line, aszNetLobbyLines[nNetLobbyLineHead], size);
    nNetLobbyLineHead = (nNetLobbyLineHead + 1) % NET_LOBBY_LINES;
    nNetLobbyLineCount--;
    return 1;
}

const char *SdlNetLobbyError(void)
{
    return szNetLobbyError;
}

void SdlNetLobbySetMission(int series, int mission)
{
    nNetLobbySeries = series > 0 ? series : 0;
    nNetLobbyMission = mission >= 0 ? mission : 0;
}

int SdlNetLobbyStarted(int *series, int *mission)
{
    if (!bNetLobbyStarted)
        return 0;
    *series = nNetLobbySeries;
    *mission = nNetLobbyMission;
    return 1;
}

const char *SdlNetLobbyStartedGame(void)
{
    return bNetLobbyStarted ? szNetLobbyStartedGame : "";
}

void SdlNetLobbyNewCode(char *code, size_t size)
{
    SDL_snprintf(code, size, NET_LOBBY_TAG_FORMAT "-%04u", NET_LOBBY_TAG_ARGUMENT (unsigned)(SDL_GetPerformanceCounter() % 10000));
}

const char *SdlNetHallError(void)
{
    return szNetHallError;
}

#ifdef SDL_NET_LOBBY

static wclobby_hall_t *pNetHall;

/* The room's free seats, 0 when it has none or this pilot is in none. */
static int NetLobbyFreeSeats(void)
{
    int seat;
    int taken = 0;

    if (pNetLobbyRoom == NULL)
        return 0;
    for (seat = 0; seat < nNetLobbySize && seat < SDL_NET_LOBBY_SEATS; seat++)
        if (seat == nNetLobbySelf || astNetLobbySeats[seat].present)
            taken++;
    return nNetLobbySize > taken ? nNetLobbySize - taken : 0;
}

int SdlNetHallEnter(const char *name)
{
    const char *server = getenv("WCLOBBY");

    if (pNetHall != NULL)
        return 1;
    szNetHallError[0] = '\0';
    pNetHall = wclobby_hall_enter(server != NULL && *server != '\0' ? server
                                                                   : "https://pqrstuvw.xyz/lobbylink",
                                  getenv("WCLOBBY_ORIGIN"), getenv("WCHALL"),
                                  name != NULL && *name != '\0' ? name : "Pilot", NET_LOBBY_TAG,
                                  szNetHallError, sizeof(szNetHallError));
    if (pNetHall == NULL)
        SdlNetLog(0, "cannot enter the public lobby: %s", szNetHallError);
    return pNetHall != NULL;
}

int SdlNetHallIn(void)
{
    return pNetHall != NULL;
}

void SdlNetHallLeave(void)
{
    if (pNetHall == NULL)
        return;
    wclobby_hall_leave(pNetHall);
    pNetHall = NULL;
}

int SdlNetHallPilots(void)
{
    return pNetHall != NULL ? wclobby_hall_pilots(pNetHall) : 0;
}

int SdlNetHallSay(const char *text)
{
    return pNetHall != NULL ? wclobby_hall_say(pNetHall, text) : SDL_NET_HALL_OUT;
}

int SdlNetHallTakeLine(char *line, size_t size)
{
    return pNetHall != NULL && wclobby_hall_take_line(pNetHall, line, size) == 1;
}

/* As a page's offer: "WC1-4821 series 2 mission 1, 1 seat free". */
int SdlNetHallAdvertise(void)
{
    char offer[96];
    char mission[32];
    int free = NetLobbyFreeSeats();

    if (pNetHall == NULL)
        return SDL_NET_HALL_OUT;
    if (free <= 0)
        return SDL_NET_HALL_NO_ROOM;
    if (nNetLobbySeries > 0)
        SDL_snprintf(mission, sizeof(mission), "series %d mission %d", nNetLobbySeries,
                     nNetLobbyMission + 1);
    else
        SDL_strlcpy(mission, "the campaign", sizeof(mission));
    SDL_snprintf(offer, sizeof(offer), "%s %s, %d seat%s free", szNetLobbyRoom, mission, free,
                 free == 1 ? "" : "s");
    return wclobby_hall_say(pNetHall, offer);
}

void SdlNetHallPoll(void)
{
    int free = NetLobbyFreeSeats();

    if (pNetHall == NULL)
        return;
    wclobby_hall_set_room(pNetHall, free > 0 ? szNetLobbyRoom : NULL, NET_LOBBY_ID, free);
}

void SdlNetHallAskRooms(void)
{
    if (pNetHall != NULL)
        wclobby_hall_ask_rooms(pNetHall);
}

/* Rooms of WC1 only: a page's of another game is no place for this one. */
int SdlNetHallTakeRoom(char *code, size_t size, int *freeSeats)
{
    char game[32];
    int got;

    if (pNetHall == NULL)
        return -1;
    while ((got = wclobby_hall_take_room(pNetHall, code, size, game, sizeof(game), freeSeats)) == 1)
        if (SDL_strcasecmp(game, NET_LOBBY_ID) == 0)
            return 1;
    return got;
}

/* The value of a key in a flat JSON object: its text, unquoted. */
static const char *NetJsonFind(const char *json, const char *key)
{
    char quoted[40];
    const char *at;

    SDL_snprintf(quoted, sizeof(quoted), "\"%s\"", key);
    at = strstr(json, quoted);
    if (at == NULL)
        return NULL;
    at += strlen(quoted);
    while (*at == ' ' || *at == ':')
        at++;
    return at;
}

static int NetJsonString(const char *json, const char *key, char *out, size_t size)
{
    const char *at = NetJsonFind(json, key);
    size_t length = 0;

    if (at == NULL || *at != '"' || size == 0)
        return 0;
    for (at++; *at != '\0' && *at != '"'; at++) {
        char c = *at;

        if (c == '\\' && at[1] != '\0') {
            at++;
            c = *at == 'n' ? ' ' : *at == 't' ? ' ' : *at;
            if (*at == 'u') {
                c = '?';
                at += at[1] && at[2] && at[3] && at[4] ? 4 : 0;
            }
        }
        if (length + 1 < size && (unsigned char)c >= ' ')
            out[length++] = c;
    }
    out[length] = '\0';
    return 1;
}

static int NetJsonTrue(const char *json, const char *key)
{
    const char *at = NetJsonFind(json, key);

    return at != NULL && strncmp(at, "true", 4) == 0;
}

static void NetJsonEscape(char *out, size_t size, const char *text)
{
    size_t length = 0;

    for (; *text != '\0' && length + 7 < size; text++) {
        unsigned char c = (unsigned char)*text;

        if (c == '"' || c == '\\') {
            out[length++] = '\\';
            out[length++] = (char)c;
        } else if (c < ' ') {
            length += (size_t)SDL_snprintf(out + length, size - length, "\\u%04x", c);
        } else {
            out[length++] = (char)c;
        }
    }
    out[length] = '\0';
}

static void NetLobbySend(int seat, const char *json)
{
    size_t length = strlen(json);
    unsigned char *data;
    uint32_t gen;

    if (pNetLobbyRoom == NULL || seat == nNetLobbySelf ||
        wclobby_peer_state(pNetLobbyRoom, (uint16_t)seat, &gen) != WCLOBBY_PEER_UP)
        return;
    data = (unsigned char *)malloc(length + 4);
    if (data == NULL)
        return;
    data[0] = 0x57;
    data[1] = 0x43;
    data[2] = 0x4C;
    data[3] = 0x01;
    memcpy(data + 4, json, length);
    wclobby_send(pNetLobbyRoom, (uint16_t)seat, gen, data, length + 4);
    free(data);
}

static void NetLobbySendAll(const char *json)
{
    int seat;

    for (seat = 0; seat < nNetLobbySize && seat < SDL_NET_LOBBY_SEATS; seat++)
        NetLobbySend(seat, json);
}

/* The host's settings, in the page's words; no mission is the campaign from
 * the barracks. */
static void NetLobbySettings(char *out, size_t size)
{
    const char *rocks = getenv("WCROCKS");
    const char *bumps = getenv("WCWINGBUMPS");
    const char *mode = getenv("WCNET_MODE");
    const char *rocksWord = "on";
    char mission[16];

    if (rocks != NULL && (strcmp(rocks, "0") == 0 || rocks[0] == 'n' || SDL_strcasecmp(rocks, "off") == 0))
        rocksWord = "off";
    else if (rocks != NULL && (strcmp(rocks, "2") == 0 || SDL_strcasecmp(rocks, "soft") == 0))
        rocksWord = "soft";
    mission[0] = '\0';
    if (nNetLobbySeries > 0)
        SDL_snprintf(mission, sizeof(mission), "%d/%d", nNetLobbySeries, nNetLobbyMission);
    SDL_snprintf(out, size,
                 "\"mission\":\"%s\",\"rocks\":\"%s\",\"wingBumps\":\"%s\",\"latency\":\"%s\"",
                 mission, rocksWord,
                 bumps != NULL && (strcmp(bumps, "0") == 0 || SDL_strcasecmp(bumps, "game") == 0)
                     ? "game" : "harmless",
                 mode != NULL && SDL_strcasecmp(mode, "high") == 0 ? "high"
                     : mode != NULL && SDL_strcasecmp(mode, "auto") == 0 ? "auto" : "low");
}

/* A hello as a page's: build "dev" is never compared with the page's own. */
static void NetLobbyHello(int seat, int reply)
{
    char json[512];
    char name[80];
    char settings[256];

    NetJsonEscape(name, sizeof(name), szNetLobbyName);
    settings[0] = '\0';
    if (SdlNetLobbyIsHost()) {
        settings[0] = ',';
        NetLobbySettings(settings + 1, sizeof(settings) - 1);
    }
    /* "pw": this game asks for a password; a page whose pilot has typed none
     * shows its box and says so. Which one is never said. */
    SDL_snprintf(json, sizeof(json),
                 "{\"t\":\"hello\",\"name\":\"%s\",\"flying\":%s,\"reply\":%s,\"game\":\"" NET_LOBBY_ID_FORMAT "\","
                 "\"build\":\"dev\"%s%s}",
                 name, bNetLobbyFlying ? "true" : "false", reply ? "true" : "false", NET_LOBBY_ID_ARGUMENT
                 szNetLobbyPassword[0] != '\0' ? ",\"pw\":true" : "", settings);
    if (seat < 0)
        NetLobbySendAll(json);
    else
        NetLobbySend(seat, json);
}

int SdlNetLobbyAvailable(void)
{
    return 1;
}

static void NetLobbyLog(int level, const char *msg)
{
    SdlNetLog(level + 1, "lobby: %s", msg);
}

int SdlNetLobbyJoin(const char *room, const char *name)
{
    wclobby_options_t options;
    const char *server = getenv("WCLOBBY");
    const char *origin = getenv("WCLOBBY_ORIGIN");
    const char *relay = getenv("WCLOBBY_RELAY");
    const char *seats = getenv("WCPLAYERS");
    int i;

    if (pNetLobbyRoom != NULL)
        return 1;
    memset(&options, 0, sizeof(options));
    options.server = server != NULL && *server != '\0' ? server : "https://pqrstuvw.xyz/lobbylink";
    options.code = room;
    options.origin = origin;
    options.create_max_players = (uint16_t)(seats != NULL && atoi(seats) >= 2 ? atoi(seats) : 2);
    options.force_relay = relay != NULL && *relay != '\0' && *relay != '0';
    wclobby_set_logger(NetLobbyLog);
    szNetLobbyError[0] = '\0';
    pNetLobbyRoom = wclobby_connect(&options, szNetLobbyError, sizeof(szNetLobbyError));
    if (pNetLobbyRoom == NULL) {
        SdlNetLog(0, "cannot join room %s: %s", room, szNetLobbyError);
        return 0;
    }
    SDL_strlcpy(szNetLobbyName, name != NULL && *name != '\0' ? name : "Pilot", sizeof(szNetLobbyName));
    SDL_strlcpy(szNetLobbyRoom, room, sizeof(szNetLobbyRoom));
    nNetLobbySelf = wclobby_self_id(pNetLobbyRoom);
    nNetLobbySize = wclobby_max_players(pNetLobbyRoom);
    memset(astNetLobbySeats, 0, sizeof(astNetLobbySeats));
    memset(abNetLobbyUp, 0, sizeof(abNetLobbyUp));
    for (i = 0; i < SDL_NET_LOBBY_SEATS; i++)
        anNetLobbyGen[i] = 0;
    bNetLobbyStarted = 0;
    bNetLobbyStartSent = 0;
    szNetLobbyStartedGame[0] = '\0';
    nNetLobbyHostPassword = -1;
    bNetLobbyRefused = 0;
    if (!bNetLobbyPasswordSet)
        SdlNetNormalPassword(getenv("WCPASSWORD"), szNetLobbyPassword, sizeof(szNetLobbyPassword));
    SdlNetLogPassword(szNetLobbyPassword);
    NetLobbyLine("You are %s, player %d of %d in room %s", szNetLobbyName, nNetLobbySelf + 1,
                 nNetLobbySize, room);
    return 1;
}

void SdlNetLobbySetPassword(const char *password)
{
    SdlNetNormalPassword(password, szNetLobbyPassword, sizeof(szNetLobbyPassword));
    bNetLobbyPasswordSet = 1;
    if (pNetLobbyRoom != NULL)
        NetLobbyHello(-1, 0);
}

int SdlNetLobbyHostPassword(void)
{
    return pNetLobbyRoom == NULL || SdlNetLobbyIsHost() ? -1 : nNetLobbyHostPassword;
}

/* A guest's password, to a host whose game has one. */
static void NetLobbySendPassword(void)
{
    char json[NET_PASSWORD_MOST * 6 + 32];
    char escaped[NET_PASSWORD_MOST * 6 + 1];

    if (szNetLobbyPassword[0] == '\0' || SdlNetLobbyIsHost())
        return;
    NetJsonEscape(escaped, sizeof(escaped), szNetLobbyPassword);
    SDL_snprintf(json, sizeof(json), "{\"t\":\"pw\",\"p\":\"%s\"}", escaped);
    NetLobbySend(0, json);
}

/* The host's answer to a guest whose game has another password than its
 * own, or none: the guest leaves (NetLobbyRefused). */
static void NetLobbyRefuse(int seat, const char *name)
{
    NetLobbySend(seat, "{\"t\":\"password\",\"ok\":false}");
    SdlNetLog(1, "room: %s's game has another password than ours, or none: told so", name);
    NetLobbyLine("%s has another password, or none: turned away", name);
}

static void NetLobbyRefused(const char *host)
{
    SdlNetLog(0, "room %s: %s's game has another password than ours%s: leaving the room",
              szNetLobbyRoom, host, szNetLobbyPassword[0] == '\0' ? " (we have none)" : "");
    SDL_snprintf(szNetLobbyError, sizeof(szNetLobbyError),
                 szNetLobbyPassword[0] == '\0'
                     ? "%s's game has a password: type it and join again"
                     : "%s's game has another password: type the same one and join again",
                 host);
    NetLobbyLine("%s", szNetLobbyError);
    SdlNetNotice(szNetLobbyError);
    bNetLobbyRefused = 1;
}

int SdlNetLobbyTakeRefusal(void)
{
    int refused = bNetLobbyRefused;

    bNetLobbyRefused = 0;
    return refused;
}

int SdlNetLobbyWaitForHost(int timeoutMs)
{
    double start = SdlNetNowMs();

    if (pNetLobbyRoom == NULL || SdlNetLobbyIsHost() || szNetLobbyPassword[0] == '\0')
        return 1;
    while (nNetLobbyHostPassword < 0 && SdlNetNowMs() - start < timeoutMs) {
        SdlNetLobbyPoll();
        if (bNetLobbyRefused)
            return 0;
        if (nNetLobbyHostPassword < 0)
            SDL_Delay(20);
    }
    return !bNetLobbyRefused;
}

int SdlNetLobbyJoined(void)
{
    return pNetLobbyRoom != NULL;
}

int SdlNetLobbyIsHost(void)
{
    return pNetLobbyRoom != NULL && nNetLobbySelf == 0;
}

void SdlNetLobbyLeave(void)
{
    if (pNetLobbyRoom == NULL)
        return;
    wclobby_close(pNetLobbyRoom);
    pNetLobbyRoom = NULL;
    nNetLobbySelf = -1;
}

void *SdlNetLobbyRoom(void)
{
    return pNetLobbyRoom;
}

static void NetLobbyMessage(int from, const char *json)
{
    SdlNetLobbySeat *seat = from < SDL_NET_LOBBY_SEATS ? &astNetLobbySeats[from] : NULL;
    char type[16];
    char name[32];
    char text[NET_LOBBY_LINE];
    char mission[16];

    if (!NetJsonString(json, "t", type, sizeof(type)))
        return;
    if (!NetJsonString(json, "name", name, sizeof(name))) {
        if (seat != NULL && seat->name[0] != '\0')
            SDL_strlcpy(name, seat->name, sizeof(name));
        else
            SDL_snprintf(name, sizeof(name), "Player %d", from + 1);
    }
    if (strcmp(type, "hello") == 0 && seat != NULL) {
        int fresh = strcmp(seat->name, name) != 0;
        int asks = NetJsonTrue(json, "pw");

        SDL_strlcpy(seat->name, name, sizeof(seat->name));
        seat->present = 1;
        seat->flying = NetJsonTrue(json, "flying");
        if (fresh)
            NetLobbyLine("%s is in the room%s", name, seat->flying ? " (flying)" : "");
        if (from == 0 && !SdlNetLobbyIsHost()) {
            nNetLobbyHostPassword = asks;
            if (asks)
                NetLobbySendPassword();
        } else if (SdlNetLobbyIsHost() && szNetLobbyPassword[0] != '\0' && !asks) {
            NetLobbyRefuse(from, name);
        }
        if (from == 0 && NetJsonString(json, "mission", mission, sizeof(mission))) {
            int series = 0;
            int number = 0;

            if (sscanf(mission, "%d/%d", &series, &number) != 2)
                series = number = 0;
            SdlNetLobbySetMission(series, number);
        }
        if (!NetJsonTrue(json, "reply"))
            NetLobbyHello(from, 1);
    } else if (strcmp(type, "chat") == 0 && NetJsonString(json, "text", text, sizeof(text))) {
        NetLobbyLine("%s: %s", name, text);
    } else if (strcmp(type, "pw") == 0 && SdlNetLobbyIsHost() && szNetLobbyPassword[0] != '\0') {
        char raw[NET_PASSWORD_MOST * 2 + 1];
        char given[NET_PASSWORD_MOST + 1];

        if (!NetJsonString(json, "p", raw, sizeof(raw)))
            raw[0] = '\0';
        SdlNetNormalPassword(raw, given, sizeof(given));
        if (strcmp(given, szNetLobbyPassword) != 0)
            NetLobbyRefuse(from, name);
    } else if (strcmp(type, "password") == 0 && from == 0 && !SdlNetLobbyIsHost() &&
               strstr(json, "\"ok\":false") != NULL) {
        NetLobbyRefused(name);
    } else if (strcmp(type, "start") == 0 && from == 0 && !bNetLobbyStarted) {
        int series = 0;
        int number = 0;

        if (NetJsonString(json, "mission", mission, sizeof(mission)) &&
            sscanf(mission, "%d/%d", &series, &number) == 2)
            SdlNetLobbySetMission(series, number);
        else
            SdlNetLobbySetMission(0, 0);
        if (!NetJsonString(json, "game", szNetLobbyStartedGame, sizeof(szNetLobbyStartedGame)))
            szNetLobbyStartedGame[0] = '\0';
        bNetLobbyStarted = 1;
        if (seat != NULL)
            seat->flying = 1;
        NetLobbyLine("%s started the game", name);
    }
}

void SdlNetLobbyPoll(void)
{
    wclobby_buf_t buf;
    uint16_t from;
    int seat;

    if (pNetLobbyRoom == NULL)
        return;
    for (seat = 0; seat < nNetLobbySize && seat < SDL_NET_LOBBY_SEATS; seat++) {
        uint32_t gen = 0;
        int state = wclobby_peer_state(pNetLobbyRoom, (uint16_t)seat, &gen);
        SdlNetLobbySeat *s = &astNetLobbySeats[seat];

        if (seat == nNetLobbySelf) {
            s->present = 1;
            s->self = 1;
            s->flying = bNetLobbyFlying;
            SDL_strlcpy(s->name, szNetLobbyName, sizeof(s->name));
            continue;
        }
        if (state == WCLOBBY_PEER_ABSENT && s->present) {
            NetLobbyLine("%s left the room", s->name[0] ? s->name : "A pilot");
            memset(s, 0, sizeof(*s));
        } else if (state != WCLOBBY_PEER_ABSENT && !s->present) {
            s->present = 1;
            SDL_snprintf(s->name, sizeof(s->name), "Player %d", seat + 1);
        }
        if (state == WCLOBBY_PEER_UP && (!abNetLobbyUp[seat] || anNetLobbyGen[seat] != gen))
            NetLobbyHello(seat, 0);
        abNetLobbyUp[seat] = state == WCLOBBY_PEER_UP;
        anNetLobbyGen[seat] = gen;
    }
    while (!bNetLobbyRefused && wclobby_recv_page(pNetLobbyRoom, 0, &from, &buf) == 1) {
        char *json = (char *)malloc(buf.len - 4 + 1);

        if (json != NULL && buf.len >= 4) {
            memcpy(json, buf.data + 4, buf.len - 4);
            json[buf.len - 4] = '\0';
            NetLobbyMessage(from, json);
        }
        free(json);
        wclobby_buf_free(&buf);
    }
}

int SdlNetLobbySeats(SdlNetLobbySeat *seats, int max)
{
    int count = nNetLobbySize < max ? nNetLobbySize : max;

    if (pNetLobbyRoom == NULL)
        return 0;
    if (count > SDL_NET_LOBBY_SEATS)
        count = SDL_NET_LOBBY_SEATS;
    memcpy(seats, astNetLobbySeats, (size_t)count * sizeof(*seats));
    return count;
}

void SdlNetLobbySay(const char *text)
{
    char json[512];
    char name[80];
    char escaped[320];

    if (pNetLobbyRoom == NULL || text == NULL || *text == '\0')
        return;
    NetJsonEscape(name, sizeof(name), szNetLobbyName);
    NetJsonEscape(escaped, sizeof(escaped), text);
    SDL_snprintf(json, sizeof(json), "{\"t\":\"chat\",\"name\":\"%s\",\"text\":\"%s\"}", name, escaped);
    NetLobbySendAll(json);
    NetLobbyLine("%s: %s", szNetLobbyName, text);
}

void SdlNetLobbyStart(void)
{
    char json[512];
    char settings[256];

    if (!SdlNetLobbyIsHost() || bNetLobbyStartSent)
        return;
    bNetLobbyStartSent = 1;
    NetLobbySettings(settings, sizeof(settings));
    SDL_snprintf(json, sizeof(json), "{\"t\":\"start\",\"game\":\"" NET_LOBBY_ID_FORMAT "\",%s}", NET_LOBBY_ID_ARGUMENT settings);
    NetLobbySendAll(json);
    NetLobbyLine("%s started the game", szNetLobbyName);
}

void SdlNetLobbySetFlying(int flying)
{
    if (bNetLobbyFlying == flying)
        return;
    bNetLobbyFlying = flying;
    if (pNetLobbyRoom != NULL)
        NetLobbyHello(-1, 0);
}

#else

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

int SdlNetLobbyAvailable(void)
{
    return 0;
}

int SdlNetLobbyJoin(const char *room, const char *name)
{
    (void)name;
    SDL_snprintf(szNetLobbyError, sizeof(szNetLobbyError),
                 "this build has no rooms (room %s)", room);
    return 0;
}

int SdlNetLobbyJoined(void)
{
    return 0;
}

int SdlNetLobbyIsHost(void)
{
    return 0;
}

void SdlNetLobbyLeave(void)
{
}

void *SdlNetLobbyRoom(void)
{
    return NULL;
}

void SdlNetLobbyPoll(void)
{
}

int SdlNetLobbySeats(SdlNetLobbySeat *seats, int max)
{
    (void)seats;
    (void)max;
    return 0;
}

void SdlNetLobbySay(const char *text)
{
    (void)text;
}

void SdlNetLobbyStart(void)
{
}

void SdlNetLobbySetFlying(int flying)
{
    bNetLobbyFlying = flying;
}

int SdlNetHallEnter(const char *name)
{
    (void)name;
    SDL_strlcpy(szNetHallError, "this build has no multiplayer rooms", sizeof(szNetHallError));
    return 0;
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

#endif
