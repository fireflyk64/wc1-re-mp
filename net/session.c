/* A WC1 co-op session, host or wingman, as dosbox3d plays one: the
 * handshake, the frame exchange at each flight frame's top, the shared
 * endings and the score. Network ids are the host's ship slots. */
#include "wc1.h"
#include "graphics/screenshot.h"
#include "net/lobby.h"
#include "net/net.h"
#include "net/net_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#define NET_ALLOWED_IDS 2
#define NET_WINDOW 6
#define NET_HEALTH_PERIOD 30
#define NET_MAX_FIRES 64
#define NET_PILOT_ICEMAN 3
/* Events: those of this machine's waiting for its next frame, those taken
 * from one frame of another machine's, and those of other machines' waiting
 * for the game's next frame. A frame of play has a few dozen at its busiest
 * (a nav point's ships, a volley from every ship and its hits); these are a
 * hundred times that, and what stops a peer that sends them without end. */
#define NET_EVENTS_KEPT 16384
#define NET_FRAME_EVENTS 4096
#define NET_EVENTS_QUEUED 16384
typedef char NetEventsFitTheWire[NET_EVENTS_KEPT <= PB_SIZE_MAX ? 1 : -1];
/* The guests' shots and hits the host plays in one frame; the rest wait for
 * the next. Each makes an event or two of the host's, so the host's frame
 * stays well within what a guest takes (transport.c), and its own spawns
 * and removals within NET_EVENTS_KEPT. */
#define NET_RELAYED_EVENTS 1024
/* A chat line's text as it is shown, logged and relayed: longer than the
 * pages' own chat lines (200 characters). */
#define NET_CHAT_MOST 256
/* How long a guest's connect waits for each of the host's addresses: a LAN
 * answers in milliseconds, and a host behind a firewall that drops it never. */
#define NET_CONNECT_MS 3000
/* How long a connection may take to send its Connect. */
#define NET_INTRODUCTION_MS 30000.0
/* Each side sends a Presence every NET_PRESENCE_EVERY_MS whatever its game
 * is doing, saying whether its game stands still in the flight (its loop's
 * top not run for NET_STILL_MS). A side that has had one from the other
 * waits for it as long as they come, and says it is paused while its game
 * stands still; one that has sent nothing for NET_QUIET_MOST_MS has gone
 * with its link up. From an older build, which sends none, a flight waits
 * NET_OLD_QUIET_MOST_MS. */
#define NET_PRESENCE_EVERY_MS 3000.0
#define NET_STILL_MS 2000.0
#define NET_PAUSED_FRESH_MS 9000.0
#define NET_QUIET_MOST_MS 30000.0
#define NET_OLD_QUIET_MOST_MS 300000.0
/* A guest that keeps sending its Presence but has acknowledged no frame
 * while it held the flight is stalled: it is left behind after
 * NET_STALL_MOST_MS while its game says it flies, after NET_PAUSE_MOST_MS
 * while it says it stands still (paused, a menu, a scene of its own) or has
 * not flown its first frame. WCNET_PAUSE=forever, for players who trust
 * each other, waits for a paused one as long as its Presence comes. The
 * host looks at least once a frame while it flies: a longer gap between
 * two looks is its own stop (a scene, the machine asleep), not a guest's. */
#define NET_STALL_MOST_MS 30000.0
#define NET_PAUSE_MOST_MS 300000.0
#define NET_HOLD_GAP_MS 1000.0

static const int anAllowedIds[NET_ALLOWED_IDS] = { 1, 3 };

typedef struct NetConfig {
    int enabled;
    int lobby;
    char room[80];
    char host[256];
    char port[16];
    char callsign[14];
    char lastName[14];
    char hostCallsign[14];
    int hostPilot;
    int mission;
    int series;
    int fps;
    int rocks;
    int wingBumps;
    int mode;
    int keepNearKm;
    int autoKeys;
    int pauseForever;
} NetConfig;

typedef struct NetClient {
    NetStream *stream;
    int greeted;
    double connectedAt;
    char callsign[32];
    int protocol;
    int inMission;
    int needsStartState;
    int requestedBriefing;
    int leftThisMission;
    int cameInMission;
    uint64_t acked;
    uint64_t lastFrame;
    double lastFrameAt;
    uint64_t lastPosition;
    double startSentAt;
    int skipPendingEvents;
    int hasObjectiveFlags;
    unsigned char objectiveFlags[16];
    int objectiveFlagCount;
    int seatSpawnFailed;
    int fps;
    /* Its Presence: whether one has come, and whether its game stands
     * still, as of when. */
    int keepsAlive;
    int paused;
    double pausedAt;
    /* How long it has held the flight without acknowledging a frame, while
     * flying and while standing still; the ack those count from, and when
     * they were last counted. flown: it has acknowledged a frame since its
     * start state. */
    uint64_t holdAck;
    double stalledMs;
    double stillMs;
    double holdCheckedAt;
    int flown;
    NetLink link;
} NetClient;

typedef struct NetPeerPresence {
    char callsign[32];
    int paused;
    double at;
} NetPeerPresence;

typedef struct NetPendingUpdate {
    wcnet_ShipUpdate pb;
    NetHealthStore health;
} NetPendingUpdate;

typedef struct NetPendingEvent {
    wcnet_Event pb;
    NetHealthStore health;
    NetGunStore gun;
} NetPendingEvent;

typedef struct NetPendingFrame {
    NetPendingUpdate updates[NET_SHIP_SLOTS];
    int updateCount;
    NetPendingEvent *events;
    int eventCount;
    int eventCap;
    wcnet_Frame extra;
    unsigned char tree[NET_TREE_SIZE];
    unsigned char flags[16];
    uint32_t humans[NET_SHIP_SLOTS];
} NetPendingFrame;

typedef struct NetPendingHealth {
    int net;
    NetHealth health;
} NetPendingHealth;

typedef struct NetFire {
    uint32_t seq;
    int missileSlot;
} NetFire;

static NetConfig stNetConfig;
static int bNetConfigRead;
static int nNetRole;
static NetListener *pNetListener;
static double fNetNextTry;
static int nNetFailures;
static int bNetAloneThisFlight;
static int bNetInFlight;
static int bNetFrameSeen;
static int bNetReplaying;
static int bNetWithinBriefedMission;
static int nNetRocks = NET_ROCKS_ON;
static int nNetWingBumps = 1;
static int nNetMode = NET_MODE_LOW;
static int nNetHighWindow = 20;
static double fNetHighSince;
static double fNetNextModeTick;
static int bNetHostWaited;
static double afNetHostFrames[128];
static int nNetHostFrameCount;
static NetLink stNetServerLink;
static uint32_t nNetEpoch = 1;
static uint64_t nNetFrameNumber;
static NetPendingFrame stNetPending;

/* The host's. */
static NetClient astNetClients[NET_SHIP_SLOTS];
static wcnet_Spawn astNetSpawns[NET_SHIP_SLOTS];
static int abNetSpawned[NET_SHIP_SLOTS];
static NetHealth astNetLastHealth[NET_SHIP_SLOTS];
static int abNetLastHealth[NET_SHIP_SLOTS];
static int nNetHealthFrames;
static int bNetHadClientInMission;
static int nNetLastMission;
static int nNetLastSeries;
static unsigned char abNetBriefingTree[NET_TREE_SIZE];
static int nNetSeats;
static int abNetSeatSlot[NET_SHIP_SLOTS];
static struct {
    int active;
    int forNet;
    int missionShip;
    int frames;
    int before[NET_SHIP_SLOTS];
} stNetSeatSpawn;
typedef struct NetClientEvent {
    wcnet_Event pb;
    int net;
} NetClientEvent;

static NetClientEvent *pNetClientEvents;
static int nNetClientEventCount;
static int nNetClientEventCap;
static int anNetClientEventsFrom[NET_SHIP_SLOTS];

/* A wingman's. */
static NetStream *pNetServer;
static int bNetDead;
static int bNetSentConnect;
static int bNetRestarted;
static int bNetHaveStartState;
static wcnet_NetworkMessage stNetStartState;
static int nNetOwnNet = -1;
static int anNetToLocal[NET_SHIP_SLOTS];
static int abNetHuman[NET_SHIP_SLOTS];
static uint64_t nNetLastServerFrame;
static double fNetLastServerFrameAt;
static double fNetLastServerFrameMs = -1.0;
static int bNetHostKeepsAlive;
static NetPeerPresence astNetPeers[NET_SHIP_SLOTS];
static uint64_t nNetLastPosition;
static int nNetPaceFps;
static NetPendingHealth astNetPendingHealth[NET_SHIP_SLOTS * 4];
static int nNetPendingHealthCount;
static wcnet_Event *pNetServerEvents;
static int nNetServerEventCount;
static int nNetServerEventCap;
static NetFire astNetFires[NET_MAX_FIRES];
static int nNetFireCount;
static unsigned nNetPredictedMissiles;
static int nNetLastWrittenStatus;
static int bNetOwnMissionOver;
static int bNetHasTree;
static unsigned char abNetTree[NET_TREE_SIZE];
static int bNetHasFlags;
static unsigned char abNetFlags[16];
static int nNetFlagCount;
static uint32_t nNetVictoryPlusOne;
static double afNetFrameTimes[128];
static int nNetFrameTimeCount;
static int bNetWarnedProtocol;
static char szNetHostCallsign[14];
static int nNetRenamedPilot = -1;
static char szNetSavedCallsign[14];
static int bNetAtExit;

static int NetEnvInt(const char *name, int fallback)
{
    const char *value = getenv(name);

    return value != NULL && *value != '\0' ? atoi(value) : fallback;
}

static void NetEnvString(const char *name, char *out, size_t size)
{
    const char *value = getenv(name);

    out[0] = '\0';
    if (value != NULL) {
        strncpy(out, value, size - 1);
        out[size - 1] = '\0';
    }
}

static int NetParseRocks(const char *value)
{
    if (value == NULL || *value == '\0')
        return NET_ROCKS_ON;
    if (strcmp(value, "0") == 0 || value[0] == 'n' || value[0] == 'N' ||
        SDL_strcasecmp(value, "off") == 0)
        return NET_ROCKS_OFF;
    if (strcmp(value, "2") == 0 || SDL_strcasecmp(value, "soft") == 0)
        return NET_ROCKS_SOFT;
    return NET_ROCKS_ON;
}

static void NetReadConfig(void)
{
    NetConfig *c = &stNetConfig;
    const char *net = getenv("WCNET");
    const char *bumps = getenv("WCWINGBUMPS");
    const char *mode = getenv("WCNET_MODE");

    if (bNetConfigRead)
        return;
    bNetConfigRead = 1;
    memset(c, 0, sizeof(*c));
    NetEnvString("WCROOM", c->room, sizeof(c->room));
    NetEnvString("WCHOST", c->host, sizeof(c->host));
    NetEnvString("WCPORT", c->port, sizeof(c->port));
    if (c->port[0] == '\0')
        strcpy(c->port, "13255");
    c->lobby = c->room[0] != '\0';
    /* The port plays alone unless told where to play. */
    c->enabled = c->lobby || c->host[0] != '\0' ||
                 (net != NULL && *net != '\0' && *net != '0') || getenv("WCPORT") != NULL;
    if (net != NULL && *net == '0')
        c->enabled = 0;
    NetEnvString("WCCALLSIGN", c->callsign, sizeof(c->callsign));
    NetEnvString("WCLASTNAME", c->lastName, sizeof(c->lastName));
    NetEnvString("WCHOSTCALLSIGN", c->hostCallsign, sizeof(c->hostCallsign));
    c->hostPilot = NetEnvInt("WCHOSTPILOT", -1);
    c->mission = NetEnvInt("MIS", -1);
    c->series = NetEnvInt("SERIES", -1);
    c->fps = NetEnvInt("WCFPS", 0);
    c->rocks = NetParseRocks(getenv("WCROCKS"));
    c->wingBumps = !(bumps != NULL && (strcmp(bumps, "0") == 0 ||
                                       SDL_strcasecmp(bumps, "game") == 0));
    c->mode = NET_MODE_LOW;
    if (mode != NULL && SDL_strcasecmp(mode, "high") == 0)
        c->mode = NET_MODE_HIGH;
    else if (mode != NULL && SDL_strcasecmp(mode, "auto") == 0)
        c->mode = 0;
    c->keepNearKm = NetEnvInt("WCKEEPNEAR", 7200);
    c->autoKeys = NetEnvInt("WCNET_AUTOKEYS", 0);
    {
        const char *pause = getenv("WCNET_PAUSE");

        c->pauseForever = pause != NULL && (SDL_strcasecmp(pause, "forever") == 0 ||
                                            strcmp(pause, "1") == 0);
    }
    nNetRocks = c->rocks;
    nNetWingBumps = c->wingBumps;
    nNetMode = c->mode == NET_MODE_HIGH ? NET_MODE_HIGH : NET_MODE_LOW;
}

int SdlNetRole(void)
{
    return nNetRole;
}

int SdlNetActive(void)
{
    return nNetRole == NET_ROLE_SERVER ||
           (nNetRole == NET_ROLE_CLIENT && !bNetDead && !bNetAloneThisFlight);
}

int SdlNetInFlight(void)
{
    return bNetInFlight;
}

int SdlNetBeforeFirstFrame(void)
{
    return bNetInFlight && !bNetFrameSeen;
}

int SdlNetReplaying(void)
{
    return bNetReplaying;
}

void SdlNetSetReplaying(int replaying)
{
    bNetReplaying = replaying;
}

int SdlNetRocksMode(void)
{
    NetReadConfig();
    return nNetRocks;
}

int SdlNetWingBumpsHarmless(void)
{
    return nNetWingBumps;
}

int SdlNetOwnNet(void)
{
    return nNetOwnNet;
}

int SdlNetKeepNearKm(void)
{
    return stNetConfig.keepNearKm;
}

static int NetSlotInUse(int slot)
{
    return slot >= 0 && slot < SPACE_OBJECT_COUNT && aeObjectClass[slot] != OBJECT_CLASS_NULL;
}

/* The entity map: the host's slots are the network ids; a wingman maps
 * them to its own, its own ship being its slot 0. */
int SdlNetToLocal(int net)
{
    /* The ids come off the wire: the host's own are its slots, in range. */
    if (net < 0 || net >= SPACE_OBJECT_COUNT)
        return NET_INVALID_SLOT;
    if (nNetRole != NET_ROLE_CLIENT || net >= NET_SHIP_SLOTS)
        return net;
    return anNetToLocal[net];
}

int SdlNetToNet(int slot)
{
    int net;

    if (nNetRole != NET_ROLE_CLIENT)
        return slot;
    if (slot < 0)
        return -1;
    if (slot >= NET_SHIP_SLOTS)
        return slot;
    for (net = 0; net < NET_SHIP_SLOTS; net++)
        if (anNetToLocal[net] == slot)
            return net;
    return -1;
}

static void NetResetEntities(void)
{
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        anNetToLocal[i] = NET_INVALID_SLOT;
        abNetHuman[i] = 0;
    }
    if (nNetOwnNet >= 0 && nNetOwnNet < NET_SHIP_SLOTS)
        anNetToLocal[nNetOwnNet] = 0;
}

void SdlNetRecordSpawn(int net, int slot)
{
    if (nNetRole != NET_ROLE_CLIENT || net <= 0 || net >= NET_SHIP_SLOTS ||
        slot < 0 || slot >= NET_SHIP_SLOTS)
        return;
    if (net == nNetOwnNet) {
        /* Our own ship's spawn on the host made a body here: the host's. */
        anNetToLocal[0] = slot;
        anNetToLocal[nNetOwnNet] = 0;
        return;
    }
    anNetToLocal[net] = slot;
}

void SdlNetRecordDespawn(int net)
{
    if (nNetRole != NET_ROLE_CLIENT || net <= 0 || net >= NET_SHIP_SLOTS ||
        net == nNetOwnNet)
        return;
    anNetToLocal[net] = NET_INVALID_SLOT;
}

void SdlNetUnmapLocal(int slot)
{
    int net = SdlNetToNet(slot);

    if (nNetRole == NET_ROLE_CLIENT && net > 0 && net < NET_SHIP_SLOTS &&
        net != nNetOwnNet)
        anNetToLocal[net] = NET_INVALID_SLOT;
}

static NetClient *NetClientForSlot(int slot)
{
    NetClient *c;

    if (slot <= 0 || slot >= NET_SHIP_SLOTS)
        return NULL;
    c = &astNetClients[slot];
    if (c->stream == NULL || !c->greeted || c->leftThisMission)
        return NULL;
    return c;
}

/* Another human's ship: a seat counts while a ship is in it, and an empty
 * slot or another object there is the game's to fly, fire and remove. */
int SdlNetIsRemotePlayerSlot(int slot)
{
    int net;

    if (slot <= 0 || slot >= NET_SHIP_SLOTS || aeObjectClass[slot] != OBJECT_CLASS_SHIP)
        return 0;
    if (nNetRole == NET_ROLE_SERVER) {
        NetClient *c = NetClientForSlot(slot);

        return c != NULL && c->inMission;
    }
    if (nNetRole != NET_ROLE_CLIENT)
        return 0;
    if (anNetToLocal[0] == slot)
        return 1;
    net = SdlNetToNet(slot);
    return net > 0 && net != nNetOwnNet && abNetHuman[net];
}

int SdlNetIsPlayerSlot(int slot)
{
    return slot == 0 || SdlNetIsRemotePlayerSlot(slot);
}

static int NetIsHumanNet(int net)
{
    if (net < 0 || net >= NET_SHIP_SLOTS)
        return 0;
    return net == 0 || abNetHuman[net];
}

/* The pending frame: what this frame's simulation did, for the next one. */
static void NetFreeExtra(wcnet_Frame *extra)
{
    if (extra->has_mission_end) {
        free(extra->mission_end.mission_tree_progress);
        free(extra->mission_end.objective_flags);
    }
    if (extra->has_player_end)
        free(extra->player_end.objective_flags);
    memset(extra, 0, sizeof(*extra));
}

static void NetResetPending(void)
{
    stNetPending.updateCount = 0;
    stNetPending.eventCount = 0;
    NetFreeExtra(&stNetPending.extra);
}

static NetPendingUpdate *NetUpdateFor(int net)
{
    int i;
    NetPendingUpdate *u;

    for (i = 0; i < stNetPending.updateCount; i++)
        if ((int)stNetPending.updates[i].pb.ship_id == net)
            return &stNetPending.updates[i];
    if (stNetPending.updateCount >= NET_SHIP_SLOTS)
        return NULL;
    u = &stNetPending.updates[stNetPending.updateCount++];
    memset(u, 0, sizeof(*u));
    u->pb.has_ship_id = true;
    u->pb.ship_id = (uint32_t)net;
    return u;
}

wcnet_Event *SdlNetQueueEvent(NetHealthStore **health, NetGunStore **gun)
{
    NetPendingEvent *e;

    /* A frame's events are counted in 16 bits on the wire (pb_size_t), and
     * a guest's can each make one of the host's: no more than these wait. */
    if (stNetPending.eventCount >= NET_EVENTS_KEPT)
        return NULL;
    if (stNetPending.eventCount == stNetPending.eventCap) {
        int cap = stNetPending.eventCap ? stNetPending.eventCap * 2 : 64;
        NetPendingEvent *events = (NetPendingEvent *)realloc(
            stNetPending.events, (size_t)cap * sizeof(NetPendingEvent));

        if (events == NULL)
            return NULL;
        stNetPending.events = events;
        stNetPending.eventCap = cap;
    }
    e = &stNetPending.events[stNetPending.eventCount++];
    memset(e, 0, sizeof(*e));
    if (health != NULL)
        *health = &e->health;
    if (gun != NULL)
        *gun = &e->gun;
    return &e->pb;
}

int SdlNetQueuedEventCount(void)
{
    return stNetPending.eventCount;
}

wcnet_Event *SdlNetQueuedEvent(int index, NetHealthStore **health)
{
    if (index < 0 || index >= stNetPending.eventCount)
        return NULL;
    if (health != NULL)
        *health = &stNetPending.events[index].health;
    return &stNetPending.events[index].pb;
}

/* A message carrying the pending frame, its arrays bound for encoding.
 * Free the arrays with NetUnbindFrame. */
static void NetBindFrame(wcnet_NetworkMessage *msg, int skipEvents)
{
    int i;
    int count;
    wcnet_Frame *frame = &msg->frame;

    *frame = stNetPending.extra;
    msg->has_frame = true;
    frame->update_count = 0;
    frame->update = NULL;
    if (stNetPending.updateCount > 0)
        frame->update = (wcnet_ShipUpdate *)malloc(
            (size_t)stNetPending.updateCount * sizeof(wcnet_ShipUpdate));
    if (frame->update != NULL) {
        frame->update_count = (pb_size_t)stNetPending.updateCount;
        for (i = 0; i < stNetPending.updateCount; i++) {
            NetPendingUpdate *u = &stNetPending.updates[i];

            if (u->pb.has_health)
                SdlNetBindHealth(&u->pb.health, &u->health);
            frame->update[i] = u->pb;
        }
    }
    if (skipEvents > stNetPending.eventCount)
        skipEvents = stNetPending.eventCount;
    /* The count and the copies below are one number: SdlNetQueueEvent keeps
     * it within pb_size_t. */
    count = stNetPending.eventCount - skipEvents;
    frame->event_count = 0;
    frame->event = NULL;
    if (count > 0)
        frame->event = (wcnet_Event *)malloc((size_t)count * sizeof(wcnet_Event));
    if (frame->event != NULL) {
        frame->event_count = (pb_size_t)count;
        for (i = skipEvents; i < stNetPending.eventCount; i++) {
            NetPendingEvent *e = &stNetPending.events[i];

            if (e->pb.has_fire && e->gun.size != 0)
                e->pb.fire.gun = (pb_bytes_array_t *)&e->gun;
            if (e->pb.has_damage && e->pb.damage.has_result)
                SdlNetBindHealth(&e->pb.damage.result, &e->health);
            frame->event[i - skipEvents] = e->pb;
        }
    }
}

static void NetUnbindFrame(wcnet_NetworkMessage *msg)
{
    free(msg->frame.update);
    free(msg->frame.event);
    msg->frame.update = NULL;
    msg->frame.event = NULL;
}

static void NetLiven(void)
{
    int i;

    for (i = 0; i < 8; i++)
        stCampaignState.personalityDeathMission[i] = 0;
}

static const char *NetCallsign(void)
{
    if (stNetConfig.callsign[0] != '\0')
        return stNetConfig.callsign;
    return aPilotEntriesList[8].callsign;
}

/* Names from the environment go into the player's record, as dosbox3d
 * writes them into WC.EXE's. */
static void NetApplyPilotNames(void)
{
    if (stNetConfig.callsign[0] != '\0') {
        strncpy(aPilotEntriesList[8].callsign, stNetConfig.callsign, 13);
        aPilotEntriesList[8].callsign[13] = '\0';
    }
    if (stNetConfig.lastName[0] != '\0') {
        strncpy(aPilotEntriesList[8].name, stNetConfig.lastName, 13);
        aPilotEntriesList[8].name[13] = '\0';
    }
}


static int bNetWaiting;
/* When the flight loop's top last ran, or a wait of the session's held the
 * game; and our Presence as last sent. */
static double fNetLoopAt;
static int bNetPresencePaused;
static double fNetPresenceAt;

static int NetGameStandsStill(void)
{
    return bNetInFlight && bNetFrameSeen && SdlNetNowMs() - fNetLoopAt > NET_STILL_MS;
}

/* Our Presence, when our game comes to stand still or flies again and every
 * NET_PRESENCE_EVERY_MS: the host's to every guest, a guest's to the host. */
static void NetPresenceTick(void)
{
    wcnet_NetworkMessage msg;
    char callsign[14];
    double now = SdlNetNowMs();
    int paused = NetGameStandsStill();
    int i;

    if (paused == bNetPresencePaused && now - fNetPresenceAt < NET_PRESENCE_EVERY_MS)
        return;
    if (paused != bNetPresencePaused)
        SdlNetLog(1, "our game %s", paused ? "stands still: the others are told we have paused"
                                           : "flies again");
    bNetPresencePaused = paused;
    fNetPresenceAt = now;
    memset(&msg, 0, sizeof(msg));
    msg.has_presence = true;
    msg.presence.has_paused = true;
    msg.presence.paused = paused != 0;
    if (nNetRole == NET_ROLE_SERVER) {
        strncpy(callsign, NetCallsign(), sizeof(callsign) - 1);
        callsign[sizeof(callsign) - 1] = '\0';
        msg.presence.has_player = true;
        msg.presence.player = 0;
        msg.presence.callsign = callsign;
        for (i = 0; i < NET_SHIP_SLOTS; i++)
            if (astNetClients[i].stream != NULL && astNetClients[i].greeted)
                SdlNetSend(astNetClients[i].stream, &msg);
    } else if (nNetRole == NET_ROLE_CLIENT && pNetServer != NULL && bNetSentConnect && !bNetDead) {
        SdlNetSend(pNetServer, &msg);
    }
}

/* Waits pump the host's events so the window stays alive, and keep the
 * link's sign of life going: the game waits, it has not paused. */
static void NetIdle(NetStream *stream, int ms)
{
    int waiting = bNetWaiting;

    fNetLoopAt = SdlNetNowMs();
    NetPresenceTick();
    bNetWaiting = 1;
    SdlPumpEventsWhileWaiting();
    bNetWaiting = waiting;
    SdlNetWait(stream, ms);
}

/* A TCP game's waits on the game's screen, with Escape the way out: they
 * were a black or still screen that nothing ended (issue #66). */
static int bNetPanelShown;
static int bNetWaitStopped;

static void NetHideWait(void)
{
    if (bNetPanelShown)
        ReleaseModalTextPanel();
    bNetPanelShown = 0;
}

static void NetShowWait(const char *text)
{
    char line[48]; /* ShowModalTextPanel holds 51 characters */

    SDL_strlcpy(line, text, sizeof(line));
    NetHideWait();
    bNetPanelShown = ShowModalTextPanel(0, "%s", line) != 0;
    bEscapePressedFlag = 0;
    bNetWaitStopped = 0;
}

/* Whether Escape has ended the wait shown. */
static int NetWaitStopped(void)
{
    if (bEscapePressedFlag) {
        bEscapePressedFlag = 0;
        FlushInputEvents();
        bNetWaitStopped = 1;
    }
    return bNetWaitStopped;
}

/* SdlNetConnectTcp's idle: the window answers, and Escape gives up. */
static int NetConnectIdle(void)
{
    int waiting = bNetWaiting;

    bNetWaiting = 1;
    SdlPumpEventsWhileWaiting();
    bNetWaiting = waiting;
    return NetWaitStopped();
}

/* What each ship slot holds, now and then, to compare machines' logs. */
static void NetLogShips(uint64_t frame)
{
    int slot;

    if (frame % 150 != 1)
        return;
    for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
        if (!NetSlotInUse(slot))
            continue;
        SdlNetLog(2, "frame %llu: slot %d net %d class %d pilot %d at (%d, %d, %d) km, "
                  "shields %d/%d armor %d %d %d %d",
                  (unsigned long long)frame, slot, SdlNetToNet(slot), (int)aeObjectClass[slot],
                  acShipRating[slot], aShipPositionsArray[slot].x / 256,
                  aShipPositionsArray[slot].y / 256, aShipPositionsArray[slot].z / 256,
                  aasShipShield[slot][0], aasShipShield[slot][1], aasShipArmor[slot][0],
                  aasShipArmor[slot][1], aasShipArmor[slot][2], aasShipArmor[slot][3]);
    }
}

/* ------------------------------------------------------------------ */
/* Starting and ending a session                                       */

static void NetDropClient(int net, const char *why)
{
    NetClient *c = &astNetClients[net];

    if (c->stream == NULL)
        return;
    SdlNetLog(1, "player %d (%s) %s", net, c->callsign[0] ? c->callsign : "?", why);
    SdlNetCloseStream(c->stream);
    memset(c, 0, sizeof(*c));
}

static void NetDrop(const char *why)
{
    if (bNetDead)
        return;
    SdlNetLog(1, "%s", why);
    bNetDead = 1;
    if (bNetInFlight)
        bNetAloneThisFlight = 1;
    SdlNetCloseStream(pNetServer);
    pNetServer = NULL;
}

static void NetEndSession(void)
{
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++)
        if (astNetClients[i].stream != NULL)
            NetDropClient(i, "leaves with the session");
    if (pNetServer != NULL)
        SdlNetCloseStream(pNetServer);
    pNetServer = NULL;
    SdlNetCloseListener(pNetListener);
    pNetListener = NULL;
    nNetRole = NET_ROLE_NONE;
    bNetDead = 0;
    bNetSentConnect = 0;
    bNetHostKeepsAlive = 0;
    memset(astNetPeers, 0, sizeof(astNetPeers));
}

static int NetSendConnect(void)
{
    wcnet_NetworkMessage msg;
    char callsign[14];

    memset(&msg, 0, sizeof(msg));
    strncpy(callsign, NetCallsign(), sizeof(callsign) - 1);
    callsign[sizeof(callsign) - 1] = '\0';
    msg.has_connect = true;
    msg.connect.callsign = callsign;
    msg.connect.has_protocol = true;
    msg.connect.protocol = NET_PROTOCOL;
    if (SdlNetSend(pNetServer, &msg) != 0)
        return 0;
    bNetSentConnect = 1;
    return 1;
}

/* The console has heard once whether a TCP game has a password (a guest
 * tries again every few seconds). */
static int bNetPasswordSaid;

static void NetStartSession(void)
{
    int isHost = 0;
    double now = SdlNetNowMs();

    NetReadConfig();
    if (!stNetConfig.enabled || nNetRole != NET_ROLE_NONE || bNetAloneThisFlight)
        return;
    if (now < fNetNextTry)
        return;
    fNetNextTry = now + 5000.0;
    memset(astNetClients, 0, sizeof(astNetClients));
    if (stNetConfig.lobby) {
        pNetListener = SdlNetJoinRoom(stNetConfig.room, &isHost);
        if (pNetListener != NULL && !isHost) {
            pNetServer = SdlNetOpenRoomHost(pNetListener, 20000);
            if (pNetServer == NULL) {
                SdlNetCloseListener(pNetListener);
                pNetListener = NULL;
            }
        }
        if (pNetListener == NULL)
            goto failed;
    } else if (stNetConfig.host[0] != '\0') {
        char password[NET_PASSWORD_MOST + 1];
        int shown = !bNetPanelShown;

        SdlNetNormalPassword(getenv("WCPASSWORD"), password, sizeof(password));
        if (!bNetPasswordSaid++)
            SdlNetLogPassword(password);
        if (shown) {
            char line[64];

            SDL_snprintf(line, sizeof(line), "Joining %s (Esc: alone)", stNetConfig.host);
            NetShowWait(line);
        }
        pNetServer = SdlNetConnectTcp(stNetConfig.host, stNetConfig.port, NET_CONNECT_MS,
                                      NetConnectIdle);
        if (shown)
            NetHideWait();
        if (pNetServer == NULL)
            goto failed;
    } else {
        char password[NET_PASSWORD_MOST + 1];

        SdlNetNormalPassword(getenv("WCPASSWORD"), password, sizeof(password));
        if (!bNetPasswordSaid++)
            SdlNetLogPassword(password);
        pNetListener = SdlNetListenTcp(stNetConfig.port);
        if (pNetListener == NULL)
            goto failed;
        isHost = 1;
    }
    nNetFailures = 0;
    bNetDead = 0;
    if (!bNetAtExit) {
        bNetAtExit = 1;
        atexit(SdlNetQuit);
    }
    if (isHost) {
        nNetRole = NET_ROLE_SERVER;
        nNetSeats = SdlNetListenerSeats(pNetListener);
        nNetEpoch = 1;
        nNetFrameNumber = 0;
        SdlNetLog(1, "hosting");
        return;
    }
    nNetRole = NET_ROLE_CLIENT;
    nNetOwnNet = -1;
    NetResetEntities();
    bNetSentConnect = 0;
    SdlNetLog(1, "joined the host");
    if (!NetSendConnect())
        NetDrop("could not introduce ourselves");
    return;

failed:
    if (nNetFailures < 5)
        nNetFailures++;
    fNetNextTry = now + (10000.0 * (1 << (nNetFailures - 1)));
    SdlNetLog(nNetFailures == 1 ? 1 : 2, "no game to join yet");
}

static void NetEnsureSession(void)
{
    if (nNetRole == NET_ROLE_CLIENT && bNetDead && !bNetInFlight)
        NetEndSession();
    if (nNetRole == NET_ROLE_NONE)
        NetStartSession();
}

/* ------------------------------------------------------------------ */
/* The host                                                            */

static int NetAllocateClient(void)
{
    int i;

    for (i = 0; i < NET_ALLOWED_IDS; i++)
        if (astNetClients[anAllowedIds[i]].stream == NULL)
            return anAllowedIds[i];
    return -1;
}

static void NetAcceptClients(void)
{
    NetStream *stream;

    while ((stream = SdlNetAccept(pNetListener)) != NULL) {
        int net = NetAllocateClient();

        if (net < 0) {
            SdlNetLog(1, "no free player slot; refusing a guest");
            SdlNetCloseStream(stream);
            continue;
        }
        memset(&astNetClients[net], 0, sizeof(NetClient));
        astNetClients[net].stream = stream;
        astNetClients[net].connectedAt = SdlNetNowMs();
        SdlNetLog(1, "a guest connects as player %d; waiting for its introduction", net);
    }
}

static int NetAnyClient(void)
{
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++)
        if (astNetClients[i].stream != NULL && astNetClients[i].greeted)
            return 1;
    return 0;
}

/* A guest on its way into this mission: it has asked for the briefing. One
 * connected from its barracks may stay there a while. */
static int NetAnyWingmanComing(void)
{
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        const NetClient *c = &astNetClients[i];

        if (c->stream != NULL && c->greeted &&
            (c->requestedBriefing || c->needsStartState || c->inMission))
            return 1;
    }
    return 0;
}

static void NetListHumans(wcnet_Frame *frame, uint32_t *humans, const NetClient *also)
{
    int i;
    int count = 0;

    humans[count++] = 0;
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        const NetClient *c = &astNetClients[i];

        if (c->stream != NULL && c->greeted && (c->inMission || c == also))
            humans[count++] = (uint32_t)i;
    }
    frame->humans = humans;
    frame->humans_count = (pb_size_t)count;
}

static int NetSendBriefing(int net)
{
    NetClient *c = &astNetClients[net];
    wcnet_NetworkMessage msg;
    int ok;

    memset(&msg, 0, sizeof(msg));
    msg.has_epoch = true;
    msg.epoch = nNetEpoch;
    msg.has_frame_number = true;
    msg.frame_number = nNetFrameNumber;
    msg.has_briefing_start = true;
    msg.briefing_start.has_mission_id = true;
    msg.briefing_start.mission_id = (uint32_t)nNetLastMission;
    msg.briefing_start.has_series_id = true;
    msg.briefing_start.series_id = (uint32_t)nNetLastSeries;
    msg.briefing_start.mission_tree_progress = SdlNetBytes(abNetBriefingTree, NET_TREE_SIZE);
    msg.briefing_start.has_rocks = true;
    msg.briefing_start.rocks = (uint32_t)nNetRocks;
    msg.briefing_start.has_wing_bumps = true;
    msg.briefing_start.wing_bumps = (uint32_t)nNetWingBumps;
    ok = SdlNetSend(c->stream, &msg) == 0;
    free(msg.briefing_start.mission_tree_progress);
    if (!ok) {
        NetDropClient(net, "is gone");
        return 0;
    }
    c->requestedBriefing = 0;
    c->needsStartState = 1;
    c->cameInMission = 0;
    SdlNetLog(1, "briefing player %d for series %d mission %d", net,
              nNetLastSeries, nNetLastMission);
    return 1;
}

/* Another player's text as it is shown, logged and sent on: its printable
 * characters, as many as fit. Any bytes arrive, of any length. */
static void NetShownText(const char *from, char *to, size_t size)
{
    size_t length = 0;

    for (; from != NULL && *from != '\0' && length + 1 < size; from++)
        if ((unsigned char)*from >= ' ' && *from != 0x7f)
            to[length++] = *from;
    to[length] = '\0';
}

static void NetHandleBriefingRequest(int net)
{
    NetClient *c = &astNetClients[net];

    if (bNetWithinBriefedMission && !c->leftThisMission) {
        SdlNetLog(1, "player %d joins the mission in progress", net);
        NetSendBriefing(net);
    } else {
        SdlNetLog(1, "player %d will get the next briefing", net);
        c->requestedBriefing = 1;
    }
}

/* A guest's shot or hit, for the next frames. Each guest has its share of
 * the queue; a hit of nothing (which a guest's game does not report) is
 * dropped. */
static void NetQueueClientEvent(const wcnet_Event *event, int net)
{
    wcnet_Event *copy;

    if (event->has_damage && event->damage.quantity == 0)
        return;
    if (nNetClientEventCount >= NET_EVENTS_QUEUED ||
        anNetClientEventsFrom[net] >= NET_EVENTS_QUEUED / NET_ALLOWED_IDS)
        return;
    if (nNetClientEventCount == nNetClientEventCap) {
        int cap = nNetClientEventCap ? nNetClientEventCap * 2 : 32;
        NetClientEvent *events = (NetClientEvent *)realloc(pNetClientEvents,
                                                           (size_t)cap * sizeof(NetClientEvent));

        if (events == NULL)
            return;
        pNetClientEvents = events;
        nNetClientEventCap = cap;
    }
    pNetClientEvents[nNetClientEventCount].net = net;
    anNetClientEventsFrom[net]++;
    copy = &pNetClientEvents[nNetClientEventCount++].pb;
    *copy = *event;
    /* The gun record is copied out of the message, which is freed. */
    if (copy->has_fire) {
        copy->fire.has_shooter = true;
        copy->fire.shooter = (uint32_t)net;
        if (copy->fire.gun != NULL)
            copy->fire.gun = SdlNetBytes(copy->fire.gun->bytes, copy->fire.gun->size);
    }
    if (copy->has_damage) {
        memset(&copy->damage.result, 0, sizeof(copy->damage.result));
        copy->damage.has_result = false;
        copy->damage.has_seed = false;
    }
}

static void NetRunClientEvents(void)
{
    int count = nNetClientEventCount < NET_RELAYED_EVENTS ? nNetClientEventCount
                                                          : NET_RELAYED_EVENTS;
    int i;

    for (i = 0; i < count; i++) {
        NetClientEvent *e = &pNetClientEvents[i];

        SdlNetReplayEvent(&e->pb, 1);
        if (e->pb.has_fire)
            free(e->pb.fire.gun);
        anNetClientEventsFrom[e->net]--;
    }
    nNetClientEventCount -= count;
    if (nNetClientEventCount > 0)
        memmove(pNetClientEvents, pNetClientEvents + count,
                (size_t)nNetClientEventCount * sizeof(NetClientEvent));
}

static void NetMergeClientLocation(int net, uint64_t frameNo, const wcnet_Location *loc)
{
    NetPendingUpdate *u = NetUpdateFor(net);

    SdlNetWriteLocation(loc, net);
    if (u != NULL) {
        u->pb.has_loc = true;
        u->pb.loc = *loc;
    }
    astNetClients[net].lastPosition = frameNo;
}

static void NetMergeClientFrame(int net, const wcnet_Frame *frame, uint64_t frameNo)
{
    NetClient *c = &astNetClients[net];
    pb_size_t i;

    if (frame->has_player_end) {
        int status = frame->player_end.has_state ? frame->player_end.state : 0;

        /* The game's endings, and no other number for its GameFlow. */
        if (status < ARCADE_STATE_LANDED || status > ARCADE_STATE_QUIT)
            status = ARCADE_STATE_QUIT;

        if (frame->player_end.objective_flags != NULL &&
            frame->player_end.objective_flags->size <= sizeof(c->objectiveFlags)) {
            c->hasObjectiveFlags = 1;
            c->objectiveFlagCount = frame->player_end.objective_flags->size;
            memcpy(c->objectiveFlags, frame->player_end.objective_flags->bytes,
                   c->objectiveFlagCount);
        }
        SdlNetLog(1, "player %d ended its flight (%d); ending the mission for everyone",
                  net, status);
        c->inMission = 0;
        c->leftThisMission = 1;
        c->needsStartState = 0;
        nArcadeState = status;
        return;
    }
    for (i = 0; i < frame->update_count; i++) {
        const wcnet_ShipUpdate *su = &frame->update[i];
        NetHealth health;

        /* The guest's own ship, while it is one. */
        if (!su->has_ship_id || (int)su->ship_id != net || !NetSlotInUse(net) ||
            aeObjectClass[net] < OBJECT_CLASS_SHIP)
            continue;
        if (su->has_loc && frameNo > c->lastPosition)
            NetMergeClientLocation(net, frameNo, &su->loc);
        if (su->has_health && SdlNetParseHealth(&su->health, &health)) {
            NetPendingUpdate *u = NetUpdateFor(net);

            SdlNetWriteHealth(net, &health, 1);
            if (u != NULL) {
                u->pb.has_health = true;
                SdlNetFillHealth(&u->pb.health, &u->health, &health);
            }
        }
    }
    for (i = 0; i < frame->event_count && i < NET_FRAME_EVENTS; i++) {
        if (frame->event[i].has_fire || frame->event[i].has_damage)
            NetQueueClientEvent(&frame->event[i], net);
    }
}

/* Takes in what a guest has sent: its introduction, its briefing request,
 * its frames. 0 when the guest has gone or broke the protocol. */
static int NetDrainClient(int net, int mergeUpdates)
{
    NetClient *c = &astNetClients[net];
    int n;

    for (n = 0; n < 64; n++) {
        wcnet_NetworkMessage msg;
        int got = SdlNetPoll(c->stream, NET_CAT_GAME, &msg);

        if (got == 0)
            return 1;
        if (got < 0)
            return 0;
        if (!c->greeted) {
            if (!msg.has_connect) {
                SdlNetFreeMessage(&msg);
                SdlNetLog(0, "player %d did not introduce itself", net);
                return 0;
            }
            c->greeted = 1;
            NetShownText(msg.connect.callsign, c->callsign, sizeof(c->callsign));
            c->protocol = msg.connect.has_protocol ? (int)msg.connect.protocol : 1;
            c->leftThisMission = 0;
            /* Not brought into the mission yet: a wingman in its barracks
             * (a TCP campaign's) comes at its briefing request, and one that
             * was sent the start state there threw it away and froze, the
             * host with it (issue #66). One flying already, at its first
             * frame. */
            c->cameInMission = bNetWithinBriefedMission;
            SdlNetLog(1, "%s connected as player %d (protocol %d)", c->callsign, net,
                      c->protocol);
        } else if (msg.has_start_briefing_req) {
            NetHandleBriefingRequest(net);
        } else if (msg.has_frame) {
            if (c->cameInMission && !c->inMission && !c->needsStartState &&
                bNetWithinBriefedMission) {
                c->cameInMission = 0;
                c->needsStartState = 1;
                SdlNetLog(1, "player %d flies already: it joins the mission in progress", net);
            }
            if (msg.epoch == nNetEpoch) {
                double now = SdlNetNowMs();

                /* An ack is of a frame this host has sent: a later one
                 * would leave the guest behind for good. */
                if (msg.frame.has_ack && msg.frame.ack > c->acked &&
                    msg.frame.ack <= nNetFrameNumber) {
                    c->acked = msg.frame.ack;
                    c->flown = 1;
                    SdlNetLinkAcked(&c->link, c->acked, msg.frame.ack_delay, now);
                }
                if (msg.frame.has_fps)
                    c->fps = (int)msg.frame.fps;
                if (msg.frame_number > c->lastFrame) {
                    c->lastFrame = msg.frame_number;
                    c->lastFrameAt = now;
                }
                if (c->inMission && (mergeUpdates || msg.frame.has_player_end))
                    NetMergeClientFrame(net, &msg.frame, msg.frame_number);
                if (msg.frame.has_flying && !msg.frame.flying && c->inMission) {
                    SdlNetLog(1, "player %d is out of the flight loop", net);
                    c->inMission = 0;
                    c->leftThisMission = 1;
                    c->needsStartState = 0;
                }
            }
        } else if (!msg.has_start_mission_req) {
            SdlNetFreeMessage(&msg);
            SdlNetLog(0, "an unexpected message from player %d", net);
            return 0;
        }
        SdlNetFreeMessage(&msg);
    }
    return 1;
}

static void NetDrainChat(int net)
{
    wcnet_NetworkMessage msg;
    int got = SdlNetPoll(astNetClients[net].stream, NET_CAT_CHAT, &msg);

    if (got <= 0)
        return;
    if (msg.has_chat && msg.chat.message != NULL) {
        wcnet_NetworkMessage relay;
        char text[NET_CHAT_MOST + 1];
        int i;

        /* The line goes on as this guest's, whatever its message says: its
         * ship, its callsign, and no more text than a line has. Ship 0 is
         * the host, whose name the other guests take from a chat. */
        NetShownText(msg.chat.message, text, sizeof(text));
        SdlNetLog(1, "chat from %s: %s", astNetClients[net].callsign, text);
        SdlNetShowChat(astNetClients[net].callsign, text, net);
        memset(&relay, 0, sizeof(relay));
        relay.has_chat = true;
        relay.chat.message = text;
        relay.chat.callsign = astNetClients[net].callsign;
        relay.chat.has_ship_id = true;
        relay.chat.ship_id = (uint32_t)net;
        for (i = 0; i < NET_SHIP_SLOTS; i++)
            if (i != net && astNetClients[i].stream != NULL && astNetClients[i].greeted)
                SdlNetSend(astNetClients[i].stream, &relay);
    } else if (msg.has_presence) {
        NetClient *c = &astNetClients[net];
        wcnet_NetworkMessage relay;
        int paused = msg.presence.has_paused && msg.presence.paused;
        int i;

        /* Its sign of life, and whether its game stands still: the other
         * guests have it as the host knows the guest. */
        if (paused != c->paused)
            SdlNetLog(1, "player %d's game %s", net, paused ? "stands still: paused" : "flies again");
        c->keepsAlive = 1;
        c->paused = paused;
        c->pausedAt = SdlNetNowMs();
        memset(&relay, 0, sizeof(relay));
        relay.has_presence = true;
        relay.presence.has_player = true;
        relay.presence.player = (uint32_t)net;
        relay.presence.has_paused = true;
        relay.presence.paused = paused != 0;
        relay.presence.callsign = c->callsign;
        for (i = 0; i < NET_SHIP_SLOTS; i++)
            if (i != net && astNetClients[i].stream != NULL && astNetClients[i].greeted)
                SdlNetSend(astNetClients[i].stream, &relay);
    }
    SdlNetFreeMessage(&msg);
}

/* What a host does between frames for guests that are not flying: their
 * introductions, briefing requests and chat. */
static void NetServiceClients(void)
{
    int i;

    NetAcceptClients();
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        NetClient *c = &astNetClients[i];

        if (c->stream == NULL)
            continue;
        if (c->greeted)
            NetDrainChat(i);
        if (c->inMission && bNetInFlight)
            continue;
        SdlNetDropBestEffort(c->stream);
        if (!NetDrainClient(i, 0))
            NetDropClient(i, "is gone");
        /* A guest says who it is at once: one that has not keeps none of
         * the two seats. */
        else if (!c->greeted && SdlNetNowMs() - c->connectedAt > NET_INTRODUCTION_MS)
            NetDropClient(i, "did not introduce itself");
    }
}

static int NetHealthShouldSend(int slot, NetHealth *health)
{
    SdlNetReadHealth(slot, health);
    if (abNetLastHealth[slot] && memcmp(&astNetLastHealth[slot], health, sizeof(*health)) == 0 &&
        nNetHealthFrames < NET_HEALTH_PERIOD)
        return 0;
    astNetLastHealth[slot] = *health;
    abNetLastHealth[slot] = 1;
    return 1;
}

static void NetPopulateServerFrame(void)
{
    int slot;

    NetListHumans(&stNetPending.extra, stNetPending.humans, NULL);
    nNetHealthFrames++;
    for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
        NetPendingUpdate *u;
        NetHealth health;

        if (!NetSlotInUse(slot))
            continue;
        u = NetUpdateFor(slot);
        if (u == NULL)
            continue;
        u->pb.has_loc = true;
        SdlNetReadLocation(slot, &u->pb.loc);
        if (!SdlNetIsRemotePlayerSlot(slot) && NetHealthShouldSend(slot, &health)) {
            u->pb.has_health = true;
            SdlNetFillHealth(&u->pb.health, &u->health, &health);
        }
    }
    if (nNetHealthFrames >= NET_HEALTH_PERIOD)
        nNetHealthFrames = 0;
}

static void NetStampPilot(wcnet_Spawn *spawn)
{
    if (spawn->has_ship_id && NetSlotInUse((int)spawn->ship_id) && spawn->ship_id < NET_SHIP_SLOTS) {
        spawn->has_pilot = true;
        spawn->pilot = (uint32_t)(unsigned char)acShipRating[spawn->ship_id];
    }
}

void SdlNetOnSpawned(const wcnet_Spawn *spawn)
{
    if (nNetRole != NET_ROLE_SERVER || !spawn->has_ship_id || spawn->ship_id >= NET_SHIP_SLOTS)
        return;
    astNetSpawns[spawn->ship_id] = *spawn;
    abNetSpawned[spawn->ship_id] = 1;
}

void SdlNetOnDespawned(int net)
{
    if (net >= 0 && net < NET_SHIP_SLOTS)
        abNetSpawned[net] = 0;
}

/* Kurasawa 2 (series 9, mission 1): the Ralari's escort Rapier is left out,
 * as dosbox3d leaves it out. */
int SdlNetMissionShipLeftOut(int missionShip)
{
    const MissionShipRecord *record;

    if (stCampaignState.currentSeries != 9 || stCampaignState.currentMission != 1 ||
        missionShip != 11)
        return 0;
    record = &aMissionShips[missionShip];
    return record->type == OBJECT_TYPE_RAPIER && record->leader >= 0 &&
           aMissionShips[record->leader].type == OBJECT_TYPE_RALARI;
}

/* A guest whose ship sits inside another human's goes on the host's wing. */
static int NetInside(int slot, int other)
{
    double dx, dy, dz, clear;

    if (!NetSlotInUse(other) || other == slot)
        return 0;
    dx = (double)aShipPositionsArray[slot].x - aShipPositionsArray[other].x;
    dy = (double)aShipPositionsArray[slot].y - aShipPositionsArray[other].y;
    dz = (double)aShipPositionsArray[slot].z - aShipPositionsArray[other].z;
    clear = 256.0 * (asObjectCollisionRadius[other] + asObjectCollisionRadius[slot]);
    return dx * dx + dy * dy + dz * dz <= clear * clear;
}

static void NetParkBeside(int slot)
{
    int others = 0;
    int i;
    double abeam;

    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        const NetClient *o = &astNetClients[i];

        if (i != slot && o->stream != NULL && o->greeted && o->inMission)
            others++;
    }
    if (NetClientForSlot(slot) == NULL)
        others = 1;
    abeam = (others % 2 == 0 ? -1.0 : 1.0) * 752.0 * (1 + others / 2);
    aShipPositionsArray[slot].x = aShipPositionsArray[0].x + (int)(aShipRightVector[0].x * abeam);
    aShipPositionsArray[slot].y = aShipPositionsArray[0].y + (int)(aShipRightVector[0].y * abeam);
    aShipPositionsArray[slot].z = aShipPositionsArray[0].z + (int)(aShipRightVector[0].z * abeam);
    aShipVelocity[slot] = aShipVelocity[0];
    aShipRightVector[slot] = aShipRightVector[0];
    aShipUpVector[slot] = aShipUpVector[0];
    aShipFwdVec[slot] = aShipFwdVec[0];
}

static void NetTakeStation(int slot)
{
    int crowded;
    int i;

    if (!NetSlotInUse(slot) || !NetSlotInUse(0))
        return;
    crowded = NetInside(slot, 0);
    for (i = 0; i < NET_SHIP_SLOTS && !crowded; i++) {
        const NetClient *o = &astNetClients[i];

        if (i != slot && o->stream != NULL && o->greeted && o->inMission)
            crowded = NetInside(slot, i);
    }
    if (crowded)
        NetParkBeside(slot);
}

/* The seats of a room of three: the mission's wingmen in formation on us
 * (records on our side, flying as wingmen of our own record or of another
 * such), then ships made for seats. */
static int NetWingSeats(int *seats)
{
    int leaders[MISSION_SHIP_STORAGE_COUNT];
    int leaderCount = 0;
    int count = 0;
    int grew = 1;
    int slot;
    int i;

    leaders[leaderCount++] = stCurrentMissionHeader.playerMissionShip;
    while (grew) {
        grew = 0;
        for (slot = 1; slot < NET_SHIP_SLOTS; slot++) {
            int ms = (int)astNetSpawns[slot].mission_ship_id;
            const MissionShipRecord *record;
            int known = 0;

            if (!abNetSpawned[slot] || !NetSlotInUse(slot) ||
                aeObjectClass[slot] != OBJECT_CLASS_SHIP || ms < 0 ||
                ms >= MISSION_SHIP_STORAGE_COUNT)
                continue;
            for (i = 0; i < count; i++)
                if (seats[i] == slot)
                    known = 1;
            if (known)
                continue;
            record = &aMissionShips[ms];
            if (record->side != SIDE_IMPERIAL || record->missionType != MISSION_TYPE_WINGMAN)
                continue;
            for (i = 0; i < leaderCount; i++)
                if (leaders[i] == record->leader)
                    break;
            if (i == leaderCount)
                continue;
            seats[count++] = slot;
            leaders[leaderCount++] = ms;
            grew = 1;
        }
    }
    for (i = 0; i < count; i++) {
        int j;

        for (j = i + 1; j < count; j++) {
            if (seats[j] < seats[i]) {
                int t = seats[i];

                seats[i] = seats[j];
                seats[j] = t;
            }
        }
    }
    for (slot = 1; slot < NET_SHIP_SLOTS; slot++) {
        int known = 0;

        if (!abNetSeatSlot[slot] || !NetSlotInUse(slot))
            continue;
        for (i = 0; i < count; i++)
            if (seats[i] == slot)
                known = 1;
        if (!known)
            seats[count++] = slot;
    }
    return count;
}

/* A guest moves to another network id: its ship there. */
static void NetMoveClient(int from, int to)
{
    NetClient c = astNetClients[to];

    astNetClients[to] = astNetClients[from];
    astNetClients[from] = c;
    SdlNetLog(1, "player %d takes slot %d", from, to);
}

/* 1 when the guest at *net has its seat (perhaps at another id), 0 when a
 * ship is being made for it. */
static int NetPlanSeat(int *net)
{
    int seats[NET_SHIP_SLOTS];
    int count;
    int i;

    if (nNetSeats < 3)
        return 1;
    count = NetWingSeats(seats);
    for (i = 0; i < count; i++)
        if (seats[i] == *net)
            return 1;
    for (i = 0; i < count; i++) {
        if (astNetClients[seats[i]].stream == NULL) {
            NetMoveClient(*net, seats[i]);
            *net = seats[i];
            return 1;
        }
    }
    if (stNetSeatSpawn.active)
        return 0;
    if (!astNetClients[*net].seatSpawnFailed && count > 0 && abNetSpawned[seats[0]]) {
        stNetSeatSpawn.active = 1;
        stNetSeatSpawn.forNet = *net;
        stNetSeatSpawn.missionShip = (int)astNetSpawns[seats[0]].mission_ship_id;
        stNetSeatSpawn.frames = 0;
        for (i = 0; i < NET_SHIP_SLOTS; i++)
            stNetSeatSpawn.before[i] = abNetSpawned[i];
        SdlNetLog(1, "a seat for player %d: mission ship %d is spawned again", *net,
                  stNetSeatSpawn.missionShip);
        SdlNetSpawnAgain(stNetSeatSpawn.missionShip, (int)astNetSpawns[seats[0]].situation_id);
        return 0;
    }
    return 1;
}

static void NetResolveSeatSpawn(void)
{
    int slot;

    if (!stNetSeatSpawn.active)
        return;
    for (slot = 1; slot < NET_SHIP_SLOTS; slot++) {
        if (abNetSpawned[slot] && !stNetSeatSpawn.before[slot] &&
            (int)astNetSpawns[slot].mission_ship_id == stNetSeatSpawn.missionShip &&
            NetSlotInUse(slot)) {
            short *offset;

            abNetSeatSlot[slot] = 1;
            NetParkBeside(slot);
            /* The seat flies on our other wing. */
            offset = &aShipFormationDeltaList[slot].x;
            *offset = (short)(*offset != 0 ? -*offset : 750);
            SdlNetLog(1, "the seat made for player %d is slot %d", stNetSeatSpawn.forNet, slot);
            stNetSeatSpawn.active = 0;
            return;
        }
    }
    if (++stNetSeatSpawn.frames > 3) {
        SdlNetLog(1, "no ship came of the spawn for player %d's seat", stNetSeatSpawn.forNet);
        astNetClients[stNetSeatSpawn.forNet].seatSpawnFailed = 1;
        stNetSeatSpawn.active = 0;
    }
}

static int NetPaceFps(void)
{
    if (stNetConfig.fps > 0)
        return stNetConfig.fps;
    return (int)(fSpaceFlightFrameRate + 0.5f);
}

static int NetSendStartState(int net)
{
    NetClient *c;
    wcnet_NetworkMessage msg;
    wcnet_ShipUpdate updates[NET_SHIP_SLOTS];
    NetHealthStore stores[NET_SHIP_SLOTS];
    wcnet_Event events[NET_SHIP_SLOTS];
    uint32_t humans[NET_SHIP_SLOTS];
    wcnet_Frame *frame;
    int slot;
    int count = 0;

    if (!NetPlanSeat(&net)) {
        astNetClients[net].needsStartState = 1;
        return 0;
    }
    c = &astNetClients[net];
    memset(&msg, 0, sizeof(msg));
    msg.has_epoch = true;
    msg.epoch = nNetEpoch;
    msg.has_frame_number = true;
    msg.frame_number = nNetFrameNumber;
    msg.has_game = true;
    msg.game.assigned_player_id = (uint32_t)net;
    msg.game.has_seat = true;
    msg.game.seat = 0;
    msg.game.has_fps = true;
    msg.game.fps = (uint32_t)NetPaceFps();
    msg.game.has_protocol = true;
    msg.game.protocol = NET_PROTOCOL;
    c->acked = nNetFrameNumber;
    c->holdAck = c->acked;
    c->stalledMs = 0;
    c->stillMs = 0;
    c->holdCheckedAt = 0;
    c->flown = 0;
    NetTakeStation(net);
    msg.game.has_starting_state = true;
    frame = &msg.game.starting_state;
    NetListHumans(frame, humans, c);
    frame->has_rocks = true;
    frame->rocks = (uint32_t)nNetRocks;
    frame->has_wing_bumps = true;
    frame->wing_bumps = (uint32_t)nNetWingBumps;
    frame->has_mode = true;
    frame->mode = (uint32_t)nNetMode;
    memset(updates, 0, sizeof(updates));
    for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
        if (!NetSlotInUse(slot))
            continue;
        updates[count].has_ship_id = true;
        updates[count].ship_id = (uint32_t)slot;
        updates[count].has_loc = true;
        SdlNetReadLocation(slot, &updates[count].loc);
        if (NetClientForSlot(slot) == NULL) {
            NetHealth health;

            SdlNetReadHealth(slot, &health);
            updates[count].has_health = true;
            SdlNetFillHealth(&updates[count].health, &stores[count], &health);
        }
        count++;
    }
    frame->update = updates;
    frame->update_count = (pb_size_t)count;
    count = 0;
    for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
        if (!abNetSpawned[slot])
            continue;
        memset(&events[count], 0, sizeof(events[count]));
        events[count].has_spawn = true;
        events[count].spawn = astNetSpawns[slot];
        NetStampPilot(&events[count].spawn);
        count++;
    }
    frame->event = events;
    frame->event_count = (pb_size_t)count;
    SdlNetLog(1, "sending the mission start state to player %d (%d ships)", net, count);
    if (SdlNetSend(c->stream, &msg) != 0) {
        NetDropClient(net, "is gone");
        return 0;
    }
    c->inMission = 1;
    c->startSentAt = SdlNetNowMs();
    SdlNetLinkReset(&c->link);
    c->fps = -1;
    c->leftThisMission = 0;
    c->lastFrame = 0;
    c->lastFrameAt = 0;
    c->lastPosition = 0;
    bNetHadClientInMission = 1;
    NetListHumans(&stNetPending.extra, stNetPending.humans, NULL);
    c->skipPendingEvents = stNetPending.eventCount;
    return 1;
}

/* An ack's delay as the wire has it: whole milliseconds, never below zero
 * nor past what a uint32 holds (a double outside it does not convert). */
static uint32_t NetAckDelay(double ms)
{
    if (!(ms > 0))
        return 0;
    if (ms >= 4294967295.0)
        return 4294967295u;
    return (uint32_t)ms;
}

static int NetWindow(void)
{
    return nNetMode == NET_MODE_HIGH ? nNetHighWindow : NET_WINDOW;
}

static int NetBehind(const NetClient *c)
{
    return c->stream != NULL && c->greeted && c->inMission &&
           nNetFrameNumber > c->acked + (uint64_t)NetWindow();
}

static int NetFramesIn(double *times, int *count, int capacity, double now)
{
    int i;
    int kept = 0;

    for (i = 0; i < *count; i++)
        if (times[i] >= now - 1000.0)
            times[kept++] = times[i];
    *count = kept;
    if (*count < capacity)
        times[(*count)++] = now;
    return *count;
}

/* Once a second in flight: the auto mode's choice, and the high-latency
 * window, which a frame's time and the worst recent round trip set. */
static void NetModeTick(void)
{
    double now = SdlNetNowMs();
    int ours = NetFramesIn(afNetHostFrames, &nNetHostFrameCount, 128, now);
    int wantsHigh = 0;
    int calm = 1;
    double worst = 0;
    double frameMs = 1000.0 / (NetPaceFps() > 0 ? NetPaceFps() : 20);
    int i;

    if (now < fNetNextModeTick)
        return;
    fNetNextModeTick = now + 1000.0;
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        NetClient *c = &astNetClients[i];
        double ceiling;

        if (c->stream == NULL || !c->greeted || !c->inMission)
            continue;
        SdlNetLinkSecond(&c->link, now, c->fps, ours);
        if (SdlNetLinkWantsHigh(&c->link, now, bNetHostWaited))
            wantsHigh = 1;
        if (!SdlNetLinkCalm(&c->link, now))
            calm = 0;
        ceiling = SdlNetLinkCeiling(&c->link, now, 5000.0);
        if (ceiling > worst)
            worst = ceiling;
    }
    nNetHighWindow = (int)((worst + 1000.0) / frameMs + 0.5);
    if (nNetHighWindow < 20)
        nNetHighWindow = 20;
    if (nNetHighWindow > 100)
        nNetHighWindow = 100;
    if (stNetConfig.mode != 0)
        return;
    if (nNetMode == NET_MODE_LOW && wantsHigh) {
        nNetMode = NET_MODE_HIGH;
        fNetHighSince = now;
        stNetPending.extra.has_mode = true;
        stNetPending.extra.mode = NET_MODE_HIGH;
        SdlNetNotice("High-latency mode: the host's game runs ahead");
    } else if (nNetMode == NET_MODE_HIGH && now - fNetHighSince > 30000.0 && calm) {
        nNetMode = NET_MODE_LOW;
        stNetPending.extra.has_mode = true;
        stNetPending.extra.mode = NET_MODE_LOW;
        SdlNetNotice("Low-latency mode");
    }
}

void SdlNetQuietLinks(void)
{
    double now = SdlNetNowMs();
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++)
        SdlNetLinkQuiet(&astNetClients[i].link, now, 5000.0);
    SdlNetLinkQuiet(&stNetServerLink, now, 5000.0);
}

/* Whether a guest that is behind has held the flight too long without
 * acknowledging a frame (NET_STALL_MOST_MS, NET_PAUSE_MOST_MS); 0 for one
 * that is not behind, whose count starts again. still: its game stands
 * still, as its last Presence said. */
static int NetStalledTooLong(NetClient *c, int behind, int still, double now, int *wasStill)
{
    double gap = c->holdCheckedAt > 0 ? now - c->holdCheckedAt : 0;

    c->holdCheckedAt = now;
    *wasStill = 0;
    if (!behind || c->acked != c->holdAck) {
        c->holdAck = c->acked;
        c->stalledMs = 0;
        c->stillMs = 0;
        return 0;
    }
    if (gap >= NET_HOLD_GAP_MS)
        gap = 0;
    if (still || !c->flown)
        c->stillMs += gap;
    else
        c->stalledMs += gap;
    if (c->stalledMs > NET_STALL_MOST_MS)
        return 1;
    *wasStill = 1;
    return !stNetConfig.pauseForever && c->stillMs > NET_PAUSE_MOST_MS;
}

/* Whether the flight waits for guests that are behind; note says which is
 * paused, if one is. A guest that has gone quiet, or has stalled, is left
 * behind. What has come is taken first: a stop of the host's own (the
 * machine asleep) finds the guests' messages waiting. */
static int NetClientsBehind(char *note, size_t noteSize)
{
    double now = SdlNetNowMs();
    int i;
    int waiting = 0;

    note[0] = '\0';
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        NetClient *c = &astNetClients[i];
        const char *name = c->callsign[0] != '\0' ? c->callsign : "A wingman";
        double most = c->keepsAlive ? NET_QUIET_MOST_MS : NET_OLD_QUIET_MOST_MS;
        int still;
        int wasStill;

        if (c->stream == NULL || !c->greeted || !c->inMission)
            continue;
        if (!NetDrainClient(i, 1)) {
            NetDropClient(i, "is gone");
            continue;
        }
        NetDrainChat(i);
        still = c->paused && now - c->pausedAt < NET_PAUSED_FRESH_MS;
        /* An older build sends no Presence, so cannot say it is paused:
         * it has the paused pilot's time. */
        if (NetStalledTooLong(c, NetBehind(c), still || !c->keepsAlive, now, &wasStill)) {
            char line[80];

            SDL_snprintf(line, sizeof(line), "%s has %s for %s", name,
                         wasStill ? "stood still" : "not kept up",
                         wasStill ? "five minutes" : "30 seconds");
            SdlNetNotice(line);
            NetDropClient(i, wasStill ? "has held the flight paused too long: flying on without it"
                                      : "has stalled: flying on without it");
            continue;
        }
        if (!NetBehind(c))
            continue;
        if (now - SdlNetStreamHeardAt(c->stream) > most) {
            char line[64];

            SDL_snprintf(line, sizeof(line), "%s has sent nothing for %s", name,
                         c->keepsAlive ? "30 seconds" : "five minutes");
            SdlNetNotice(line);
            NetDropClient(i, "has sent nothing for too long: flying on without it");
            continue;
        }
        if (!waiting && still)
            SDL_snprintf(note, noteSize, "%s paused", name);
        waiting = 1;
    }
    return waiting;
}

static void NetFlushOutgoingFrame(void)
{
    wcnet_NetworkMessage positions;
    wcnet_ShipUpdate updates[NET_SHIP_SLOTS];
    int bestEffort = nNetMode == NET_MODE_HIGH && !stNetPending.extra.has_mission_end;
    int i;

    /* The high-latency mode sends the positions twice, the second time by
     * the channel that does not wait for losses. */
    memset(&positions, 0, sizeof(positions));
    if (bestEffort) {
        int count = 0;

        for (i = 0; i < stNetPending.updateCount; i++) {
            if (!stNetPending.updates[i].pb.has_loc)
                continue;
            memset(&updates[count], 0, sizeof(updates[count]));
            updates[count].has_ship_id = true;
            updates[count].ship_id = stNetPending.updates[i].pb.ship_id;
            updates[count].has_loc = true;
            updates[count].loc = stNetPending.updates[i].pb.loc;
            count++;
        }
        positions.has_epoch = true;
        positions.epoch = nNetEpoch;
        positions.has_frame_number = true;
        positions.frame_number = nNetFrameNumber - 1;
        positions.has_frame = true;
        positions.frame.update = updates;
        positions.frame.update_count = (pb_size_t)count;
        bestEffort = count > 0;
    }
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        NetClient *c = &astNetClients[i];
        wcnet_NetworkMessage msg;
        int ended;

        if (c->stream == NULL || !c->greeted || !c->inMission)
            continue;
        memset(&msg, 0, sizeof(msg));
        msg.has_epoch = true;
        msg.epoch = nNetEpoch;
        msg.has_frame_number = true;
        msg.frame_number = nNetFrameNumber - 1;
        NetBindFrame(&msg, c->skipPendingEvents);
        c->skipPendingEvents = 0;
        if (c->lastFrame > 0) {
            msg.frame.has_ack = true;
            msg.frame.ack = c->lastFrame;
            msg.frame.has_ack_delay = true;
            msg.frame.ack_delay = NetAckDelay(SdlNetNowMs() - c->lastFrameAt);
        }
        ended = msg.frame.has_mission_end;
        SdlNetLinkSent(&c->link, msg.frame_number, SdlNetNowMs());
        if (SdlNetSend(c->stream, &msg) != 0)
            NetDropClient(i, "is gone");
        else if (ended)
            c->inMission = 0;
        else if (bestEffort)
            SdlNetSendBestEffort(c->stream, &positions);
        NetUnbindFrame(&msg);
    }
    NetResetPending();
}

static void NetServerExchange(int serverOnlyFlush)
{
    int i;
    int e;

    nNetFrameNumber++;
    NetLogShips(nNetFrameNumber);
    NetPopulateServerFrame();
    for (e = 0; e < stNetPending.eventCount; e++)
        if (stNetPending.events[e].pb.has_spawn)
            NetStampPilot(&stNetPending.events[e].pb.spawn);
    NetResolveSeatSpawn();
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        NetClient *c = &astNetClients[i];

        if (c->stream == NULL || !c->greeted)
            continue;
        if (c->needsStartState) {
            c->needsStartState = 0;
            if (!NetSendStartState(i))
                continue;
            /* A guest that moved to another seat is drained there. */
            if (astNetClients[i].stream == NULL || !astNetClients[i].inMission)
                continue;
        }
        if (!c->inMission)
            continue;
        if (!NetDrainClient(i, !serverOnlyFlush)) {
            NetDropClient(i, "is gone");
            continue;
        }
        if (!serverOnlyFlush) {
            for (e = 0; e < 64; e++) {
                wcnet_NetworkMessage msg;
                pb_size_t u;

                if (SdlNetPollBestEffort(c->stream, &msg) <= 0)
                    break;
                if (msg.epoch == nNetEpoch && msg.has_frame && msg.frame_number > c->lastPosition &&
                    NetSlotInUse(i)) {
                    for (u = 0; u < msg.frame.update_count; u++) {
                        const wcnet_ShipUpdate *su = &msg.frame.update[u];

                        if (su->has_ship_id && (int)su->ship_id == i && su->has_loc)
                            NetMergeClientLocation(i, msg.frame_number, &su->loc);
                    }
                }
                SdlNetFreeMessage(&msg);
            }
        }
    }
    NetServiceClients();
    if (serverOnlyFlush) {
        NetFlushOutgoingFrame();
        return;
    }
    NetModeTick();
    {
        double waitStart = SdlNetNowMs();
        char note[64];

        while (NetClientsBehind(note, sizeof(note))) {
            SdlShowWaitNote(note);
            NetIdle(NULL, 2);
        }
        SdlShowWaitNote(NULL);
        bNetHostWaited = SdlNetNowMs() - waitStart > 5.0;
    }
    NetRunClientEvents();
    NetFlushOutgoingFrame();
}

void SdlNetFlushNow(void)
{
    if (nNetRole == NET_ROLE_SERVER && bNetInFlight)
        NetServerExchange(1);
}

static void NetServerReset(void)
{
    int i;

    memset(abNetSpawned, 0, sizeof(abNetSpawned));
    memset(abNetSeatSlot, 0, sizeof(abNetSeatSlot));
    stNetSeatSpawn.active = 0;
    memset(abNetLastHealth, 0, sizeof(abNetLastHealth));
    nNetHealthFrames = 0;
    nNetEpoch++;
    nNetFrameNumber = 0;
    bNetHadClientInMission = 0;
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        astNetClients[i].leftThisMission = 0;
        astNetClients[i].cameInMission = 0;
        astNetClients[i].hasObjectiveFlags = 0;
        astNetClients[i].seatSpawnFailed = 0;
    }
    for (i = 0; i < nNetClientEventCount; i++)
        if (pNetClientEvents[i].pb.has_fire)
            free(pNetClientEvents[i].pb.fire.gun);
    nNetClientEventCount = 0;
    memset(anNetClientEventsFrom, 0, sizeof(anNetClientEventsFrom));
    NetResetPending();
}

/* ------------------------------------------------------------------ */
/* The wingman                                                         */

static void NetQueueServerEvent(const wcnet_Event *event)
{
    wcnet_Event *copy;

    if (nNetServerEventCount >= NET_EVENTS_QUEUED)
        return;
    if (nNetServerEventCount == nNetServerEventCap) {
        int cap = nNetServerEventCap ? nNetServerEventCap * 2 : 64;
        wcnet_Event *events = (wcnet_Event *)realloc(pNetServerEvents,
                                                     (size_t)cap * sizeof(wcnet_Event));

        if (events == NULL)
            return;
        pNetServerEvents = events;
        nNetServerEventCap = cap;
    }
    copy = &pNetServerEvents[nNetServerEventCount++];
    *copy = *event;
    /* The message the event came in is freed before the replay runs. */
    if (copy->has_fire && copy->fire.gun != NULL)
        copy->fire.gun = SdlNetBytes(copy->fire.gun->bytes, copy->fire.gun->size);
    if (copy->has_damage && copy->damage.has_result) {
        NetHealth health;
        NetHealthStore *store = NULL;

        /* The result's arrays are the message's: copied, or it is dropped. */
        if (SdlNetParseHealth(&copy->damage.result, &health))
            store = (NetHealthStore *)malloc(sizeof(NetHealthStore));
        if (store != NULL) {
            SdlNetFillHealth(&copy->damage.result, store, &health);
        } else {
            copy->damage.has_result = false;
            memset(&copy->damage.result, 0, sizeof(copy->damage.result));
        }
    }
}

static void NetFreeServerEvent(wcnet_Event *event)
{
    if (event->has_fire)
        free(event->fire.gun);
    if (event->has_damage && event->damage.has_result)
        free(event->damage.result.shield);
}

static void NetRunServerEvents(void)
{
    int i;

    SdlNetStartReplays();
    for (i = 0; i < nNetServerEventCount; i++) {
        SdlNetReplayEvent(&pNetServerEvents[i], 0);
        NetFreeServerEvent(&pNetServerEvents[i]);
    }
    nNetServerEventCount = 0;
}

static void NetApplyPendingHealth(void)
{
    int i;

    for (i = 0; i < nNetPendingHealthCount; i++) {
        int net = astNetPendingHealth[i].net;
        int slot = SdlNetToLocal(net);

        if (slot == NET_INVALID_SLOT || slot == 0 || slot >= NET_SHIP_SLOTS)
            continue;
        SdlNetWriteHealth(slot, &astNetPendingHealth[i].health, NetIsHumanNet(net));
    }
    nNetPendingHealthCount = 0;
}

static void NetKeepBytes(const pb_bytes_array_t *from, unsigned char *to, size_t size,
                         int *have, int *count)
{
    *have = 0;
    if (from == NULL || from->size > size)
        return;
    memcpy(to, from->bytes, from->size);
    *have = 1;
    if (count != NULL)
        *count = from->size;
}

static void NetApplyFrame(const wcnet_Frame *frame, int applyOwnLocation, int applyLoc)
{
    pb_size_t i;

    if (frame->has_mission_end) {
        const wcnet_MissionEnd *end = &frame->mission_end;

        if (end->has_game_update && end->game_update >= ARCADE_STATE_LANDED &&
            end->game_update <= ARCADE_STATE_QUIT) {
            nArcadeState = end->game_update;
            nNetLastWrittenStatus = end->game_update;
            NetKeepBytes(end->mission_tree_progress, abNetTree, sizeof(abNetTree),
                         &bNetHasTree, NULL);
            NetKeepBytes(end->objective_flags, abNetFlags, sizeof(abNetFlags),
                         &bNetHasFlags, &nNetFlagCount);
            SdlNetLog(1, "the host ended the mission (%d)", end->game_update);
        }
        if (end->has_landed_on_plus_one) {
            int slot = SdlNetToLocal((int)end->landed_on_plus_one - 1);

            /* The landing draws that ship: one that is there. */
            if (slot > 0 && slot < NET_SHIP_SLOTS && NetSlotInUse(slot))
                nPlayerCollisionObject = (short)slot;
        }
        if (end->has_victory_points_plus_one)
            nNetVictoryPlusOne = end->victory_points_plus_one;
    }
    if (frame->has_wing_bumps)
        nNetWingBumps = (int)frame->wing_bumps;
    if (frame->humans_count > 0) {
        memset(abNetHuman, 0, sizeof(abNetHuman));
        for (i = 0; i < frame->humans_count; i++)
            if (frame->humans[i] < NET_SHIP_SLOTS)
                abNetHuman[frame->humans[i]] = 1;
    }
    if (frame->has_rocks && (int)frame->rocks != nNetRocks)
        SdlNetSetRocks((int)frame->rocks);
    if (frame->has_mode && (frame->mode == NET_MODE_LOW || frame->mode == NET_MODE_HIGH) &&
        (int)frame->mode != nNetMode) {
        nNetMode = (int)frame->mode;
        SdlNetLog(1, "exchange mode %d, the host's word", nNetMode);
        if (bNetInFlight)
            SetSpaceFlightFrameTiming();
    }
    for (i = 0; i < frame->update_count; i++) {
        const wcnet_ShipUpdate *su = &frame->update[i];
        int own;
        int slot;

        if (!su->has_ship_id)
            continue;
        own = (int)su->ship_id == nNetOwnNet;
        slot = own ? 0 : SdlNetToLocal((int)su->ship_id);
        if (slot == NET_INVALID_SLOT || slot >= NET_SHIP_SLOTS)
            continue;
        if (su->has_loc && applyLoc && (!own || applyOwnLocation))
            SdlNetWriteLocation(&su->loc, slot);
        if (su->has_health && !own && nNetPendingHealthCount < NET_SHIP_SLOTS * 4) {
            NetPendingHealth *h = &astNetPendingHealth[nNetPendingHealthCount];

            if (SdlNetParseHealth(&su->health, &h->health)) {
                h->net = (int)su->ship_id;
                nNetPendingHealthCount++;
            }
        }
    }
    for (i = 0; i < frame->event_count && i < NET_FRAME_EVENTS; i++)
        NetQueueServerEvent(&frame->event[i]);
}

static void NetApplyStartState(wcnet_NetworkMessage *msg)
{
    const wcnet_Game *game = &msg->game;

    nNetOwnNet = (int)game->assigned_player_id;
    NetResetEntities();
    if (!game->has_protocol && !bNetWarnedProtocol) {
        bNetWarnedProtocol = 1;
        SdlNetNotice("The host's DOSBox predates the hit results: hits may differ");
    }
    if (game->has_starting_state)
        NetApplyFrame(&game->starting_state, 1, 1);
    nNetLastPosition = 0;
    if (game->has_fps && game->fps > 0)
        nNetPaceFps = (int)game->fps;
    nNetEpoch = msg->epoch;
    nNetFrameNumber = msg->frame_number;
    nNetLastServerFrame = msg->frame_number;
    /* A wingman who joins a mission in progress acks the start state's frame
     * first: its delay counts from now, not from a frame of an earlier
     * mission or from none (0, the clock's zero: some 6e9 ms after boot). */
    fNetLastServerFrameAt = SdlNetNowMs();
    fNetLastServerFrameMs = -1.0;
    nNetFrameTimeCount = 0;
    SdlNetLinkReset(&stNetServerLink);
    SdlNetLog(1, "we are player %d; epoch %u frame %llu", nNetOwnNet, nNetEpoch,
              (unsigned long long)nNetFrameNumber);
}

/* Every frame the host has sent, in order; 1 when at least one came. */
static int NetTakeServerFrames(void)
{
    int any = 0;
    int n;

    for (n = 0; n < 16; n++) {
        wcnet_NetworkMessage msg;
        int got = SdlNetPoll(pNetServer, NET_CAT_GAME, &msg);
        int applyOwn = 0;
        int applyLoc;
        int stop;
        pb_size_t i;

        if (got == 0)
            break;
        if (got < 0 || !msg.has_frame) {
            if (got > 0)
                SdlNetFreeMessage(&msg);
            NetDrop("lost the host while waiting for a frame");
            return 1;
        }
        any = 1;
        if (msg.epoch != nNetEpoch) {
            SdlNetFreeMessage(&msg);
            continue;
        }
        for (i = 0; i < msg.frame.event_count; i++)
            if (msg.frame.event[i].has_autopiloting)
                applyOwn = 1;
        nNetLastServerFrame = msg.frame_number;
        fNetLastServerFrameAt = SdlNetNowMs();
        fNetLastServerFrameMs = fNetLastServerFrameAt;
        if (msg.frame.has_ack)
            SdlNetLinkAcked(&stNetServerLink, msg.frame.ack, msg.frame.ack_delay,
                            fNetLastServerFrameAt);
        applyLoc = applyOwn || msg.frame_number > nNetLastPosition;
        NetApplyFrame(&msg.frame, applyOwn, applyLoc);
        if (applyLoc)
            nNetLastPosition = msg.frame_number;
        stop = msg.frame.has_mission_end || applyOwn;
        SdlNetFreeMessage(&msg);
        if (stop)
            break;
    }
    return any;
}

static void NetTakePositions(void)
{
    wcnet_NetworkMessage best;
    int any = 0;
    int n;

    memset(&best, 0, sizeof(best));
    for (n = 0; n < 64; n++) {
        wcnet_NetworkMessage msg;

        if (SdlNetPollBestEffort(pNetServer, &msg) <= 0)
            break;
        if (msg.epoch == nNetEpoch && msg.has_frame && msg.frame_number > nNetLastPosition &&
            (!any || msg.frame_number > best.frame_number)) {
            if (any)
                SdlNetFreeMessage(&best);
            best = msg;
            any = 1;
        } else {
            SdlNetFreeMessage(&msg);
        }
    }
    if (any) {
        NetApplyFrame(&best.frame, 0, 1);
        nNetLastPosition = best.frame_number;
        SdlNetFreeMessage(&best);
    }
}

/* The host's callsign, from its chat: dosbox3d's note_leader_callsign. */
static void NetNoteHostCallsign(const wcnet_Chat *chat)
{
    if (chat->ship_id == 0 && chat->callsign != NULL && strlen(chat->callsign) > 1 &&
        strcmp(chat->callsign, "BLUEHAIR") != 0)
        SDL_strlcpy(szNetHostCallsign, chat->callsign, sizeof(szNetHostCallsign));
}

/* On a wingman the host's body wears a wingman's face (Iceman by default):
 * it bears the host's callsign, the pilot's own coming back as the flight
 * ends, before the debriefing and the save. The callsign is another player's
 * bytes, and the game expands a '$' in a radio line: printable ASCII but
 * that goes in. */
static void NetLeaderNameTick(void)
{
    static int calls;
    const char *wanted = stNetConfig.hostCallsign[0] != '\0' ? stNetConfig.hostCallsign
                                                              : szNetHostCallsign;
    PilotRecord *record;
    char name[14];
    int slot = anNetToLocal[0];
    int pilot;
    int i;

    if (++calls % 20 != 0 || wanted[0] == '\0' || slot <= 0 || slot >= NET_SHIP_SLOTS ||
        !NetSlotInUse(slot))
        return;
    pilot = acShipRating[slot];
    if (pilot < 0 || pilot > 7 || apWingmanPilotsList[pilot] == NULL)
        return;
    memset(name, 0, sizeof(name));
    for (i = 0; *wanted != '\0' && i < 13; wanted++)
        if (*wanted >= ' ' && *wanted <= '~' && *wanted != '$')
            name[i++] = (char)SDL_toupper((unsigned char)*wanted);
    if (i == 0)
        return;
    record = apWingmanPilotsList[pilot];
    if (nNetRenamedPilot != pilot) {
        if (nNetRenamedPilot >= 0)
            memcpy(apWingmanPilotsList[nNetRenamedPilot]->callsign, szNetSavedCallsign,
                   sizeof(szNetSavedCallsign));
        memcpy(szNetSavedCallsign, record->callsign, sizeof(szNetSavedCallsign));
        nNetRenamedPilot = pilot;
    }
    memcpy(record->callsign, name, sizeof(name));
}

static void NetLeaderNameRestore(void)
{
    if (nNetRenamedPilot < 0)
        return;
    memcpy(apWingmanPilotsList[nNetRenamedPilot]->callsign, szNetSavedCallsign,
           sizeof(szNetSavedCallsign));
    nNetRenamedPilot = -1;
}

static void NetPollClientChat(void)
{
    wcnet_NetworkMessage msg;
    int got = SdlNetPoll(pNetServer, NET_CAT_CHAT, &msg);

    if (!bNetInFlight || nNetMode != NET_MODE_HIGH)
        SdlNetDropBestEffort(pNetServer);
    if (got < 0) {
        NetDrop("lost the host");
        return;
    }
    if (got == 0)
        return;
    if (msg.has_chat && msg.chat.message != NULL) {
        NetNoteHostCallsign(&msg.chat);
        SdlNetShowChat(msg.chat.callsign, msg.chat.message, (int)msg.chat.ship_id);
    } else if (msg.has_presence) {
        /* Another pilot's: whether its game stands still. The host's own is
         * its sign of life; a guest's comes relayed by the host. */
        int player = msg.presence.has_player ? (int)msg.presence.player : 0;

        if (player == 0)
            bNetHostKeepsAlive = 1;
        if (player >= 0 && player < NET_SHIP_SLOTS) {
            NetShownText(msg.presence.callsign, astNetPeers[player].callsign,
                         sizeof(astNetPeers[player].callsign));
            astNetPeers[player].paused = msg.presence.has_paused && msg.presence.paused;
            astNetPeers[player].at = SdlNetNowMs();
        }
    }
    SdlNetFreeMessage(&msg);
}

/* Who the guest's wait is for, when that pilot's game stands still: "" when
 * none is. */
static const char *NetPausedNote(void)
{
    static char note[64];
    double now = SdlNetNowMs();
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        const NetPeerPresence *p = &astNetPeers[i];

        if (p->paused && now - p->at < NET_PAUSED_FRESH_MS) {
            SDL_snprintf(note, sizeof(note), "%s paused",
                         p->callsign[0] != '\0' ? p->callsign : i == 0 ? "The host" : "A wingman");
            return note;
        }
    }
    return "";
}

/* Whether a wait for the host that began at since has gone on too long:
 * the link is then dropped, and the flight goes on alone. A host that
 * keeps the link alive has gone quiet when nothing at all has come from it
 * for NET_QUIET_MOST_MS; an older one, with no frame since since for
 * NET_OLD_QUIET_MOST_MS. What has come is taken before this is asked. */
static int NetHostTooQuiet(double since)
{
    double now = SdlNetNowMs();

    if (bNetHostKeepsAlive ? now - SdlNetStreamHeardAt(pNetServer) <= NET_QUIET_MOST_MS
                           : now - since <= NET_OLD_QUIET_MOST_MS)
        return 0;
    SdlNetNotice(bNetHostKeepsAlive ? "The host has sent nothing for 30 seconds: flying on alone"
                                    : "The host has sent nothing for five minutes: flying on alone");
    NetDrop(bNetHostKeepsAlive ? "the host has sent nothing for 30 seconds"
                               : "the host has sent nothing for five minutes");
    return 1;
}

/* A moment of a guest's wait for the host's frame: what has come is taken,
 * and the picture says who is paused, if anyone is. */
static void NetClientWaitIdle(void)
{
    NetPollClientChat();
    SdlShowWaitNote(NetPausedNote());
    NetIdle(pNetServer, 2);
}

static int NetWaitStartState(void)
{
    double since = SdlNetNowMs();

    while (!bNetHaveStartState && !bNetDead) {
        wcnet_NetworkMessage msg;
        int got = SdlNetPoll(pNetServer, NET_CAT_GAME, &msg);

        if (got < 0) {
            NetDrop("lost the host while waiting for the mission start");
            return 0;
        }
        if (got == 0) {
            if (NetHostTooQuiet(since))
                return 0;
            NetPollClientChat();
            NetIdle(pNetServer, 5);
            continue;
        }
        if (msg.has_game) {
            stNetStartState = msg;
            bNetHaveStartState = 1;
            break;
        }
        SdlNetFreeMessage(&msg);
    }
    return bNetHaveStartState;
}

static void NetPopulateOwnUpdate(wcnet_NetworkMessage *msg)
{
    NetPendingUpdate *u = NetUpdateFor(nNetOwnNet);
    NetHealth health;

    (void)msg;
    if (u == NULL)
        return;
    u->pb.has_loc = true;
    SdlNetReadLocation(0, &u->pb.loc);
    nNetHealthFrames++;
    if (NetHealthShouldSend(0, &health)) {
        u->pb.has_health = true;
        SdlNetFillHealth(&u->pb.health, &u->health, &health);
    }
    if (nNetHealthFrames >= NET_HEALTH_PERIOD)
        nNetHealthFrames = 0;
}

static int NetFramesLastSecond(double now)
{
    int i;
    int kept = 0;

    for (i = 0; i < nNetFrameTimeCount; i++)
        if (afNetFrameTimes[i] >= now - 1000.0)
            afNetFrameTimes[kept++] = afNetFrameTimes[i];
    nNetFrameTimeCount = kept;
    if (nNetFrameTimeCount < (int)(sizeof(afNetFrameTimes) / sizeof(afNetFrameTimes[0])))
        afNetFrameTimes[nNetFrameTimeCount++] = now;
    return nNetFrameTimeCount;
}

static void NetClientFrameTop(void)
{
    wcnet_NetworkMessage msg;
    double now;

    if (bNetDead)
        return;
    if (bNetRestarted) {
        if (!NetWaitStartState())
            return;
        bNetRestarted = 0;
        bNetHaveStartState = 0;
        NetApplyStartState(&stNetStartState);
        SdlNetFreeMessage(&stNetStartState);
        if (bNetInFlight)
            SetSpaceFlightFrameTiming();
        NetRunServerEvents();
        NetApplyPendingHealth();
    }
    memset(&msg, 0, sizeof(msg));
    msg.has_epoch = true;
    msg.epoch = nNetEpoch;
    msg.has_frame_number = true;
    msg.frame_number = ++nNetFrameNumber;
    NetLogShips(nNetLastServerFrame);
    NetLeaderNameTick();
    NetPopulateOwnUpdate(&msg);
    now = SdlNetNowMs();
    NetBindFrame(&msg, 0);
    msg.frame.has_ack = true;
    msg.frame.ack = nNetLastServerFrame;
    if (nNetLastServerFrame > 0) {
        msg.frame.has_ack_delay = true;
        msg.frame.ack_delay = NetAckDelay(now - fNetLastServerFrameAt);
    }
    msg.frame.has_fps = true;
    msg.frame.fps = (uint32_t)NetFramesLastSecond(now);
    SdlNetLinkSent(&stNetServerLink, nNetFrameNumber, now);
    if (SdlNetSend(pNetServer, &msg) != 0) {
        NetUnbindFrame(&msg);
        NetResetPending();
        NetDrop("lost the host while sending a frame");
        return;
    }
    NetUnbindFrame(&msg);
    if (nNetMode == NET_MODE_HIGH) {
        wcnet_NetworkMessage positions;
        wcnet_ShipUpdate update;

        memset(&positions, 0, sizeof(positions));
        memset(&update, 0, sizeof(update));
        positions.has_epoch = true;
        positions.epoch = nNetEpoch;
        positions.has_frame_number = true;
        positions.frame_number = nNetFrameNumber;
        positions.has_frame = true;
        update.has_ship_id = true;
        update.ship_id = (uint32_t)nNetOwnNet;
        update.has_loc = true;
        SdlNetReadLocation(0, &update.loc);
        positions.frame.update = &update;
        positions.frame.update_count = 1;
        SdlNetSendBestEffort(pNetServer, &positions);
    }
    NetResetPending();
    NetPollClientChat();
    if (nNetMode == NET_MODE_HIGH) {
        double silence = SdlNetLinkCeiling(&stNetServerLink, SdlNetNowMs(), 5000.0) + 1000.0;

        if (silence < 1500.0)
            silence = 1500.0;
        NetTakePositions();
        if (!NetTakeServerFrames() && fNetLastServerFrameMs >= 0 &&
            SdlNetNowMs() - fNetLastServerFrameMs > silence) {
            while (!bNetDead && !NetTakeServerFrames() && !NetHostTooQuiet(fNetLastServerFrameMs))
                NetClientWaitIdle();
        }
    } else {
        double since = SdlNetNowMs();

        while (!bNetDead && !NetTakeServerFrames() && !NetHostTooQuiet(since))
            NetClientWaitIdle();
    }
    SdlShowWaitNote(NULL);
    if (bNetDead)
        return;
    NetRunServerEvents();
    NetApplyPendingHealth();
}

static void NetClientReset(void)
{
    int i;

    /* The host's events not yet played belong to the flight that ended. */
    for (i = 0; i < nNetServerEventCount; i++)
        NetFreeServerEvent(&pNetServerEvents[i]);
    nNetServerEventCount = 0;
    NetResetEntities();
    memset(abNetHuman, 0, sizeof(abNetHuman));
    nNetFireCount = 0;
    nNetPredictedMissiles = 0;
    nNetPendingHealthCount = 0;
    memset(abNetLastHealth, 0, sizeof(abNetLastHealth));
    nNetHealthFrames = 0;
    bNetRestarted = 1;
    bNetOwnMissionOver = 0;
    SdlNetResetReplays();
}

static void NetSendPlayerEnd(int status, int flying)
{
    wcnet_NetworkMessage msg;
    unsigned char flags[16];
    int count;

    memset(&msg, 0, sizeof(msg));
    msg.has_epoch = true;
    msg.epoch = nNetEpoch;
    msg.has_frame_number = true;
    msg.frame_number = ++nNetFrameNumber;
    msg.has_frame = true;
    if (!flying) {
        msg.frame.has_flying = true;
        msg.frame.flying = false;
    }
    if (status > 0) {
        msg.frame.has_player_end = true;
        msg.frame.player_end.has_state = true;
        msg.frame.player_end.state = (wcnet_GameState)status;
        SdlNetReadObjectiveFlags(flags, &count);
        if (count > 0)
            msg.frame.player_end.objective_flags = SdlNetBytes(flags, (size_t)count);
        bNetOwnMissionOver = 1;
    }
    if (SdlNetSend(pNetServer, &msg) != 0)
        NetDrop("lost the host");
    free(msg.frame.player_end.objective_flags);
}

/* Predicted shots, to recognise their echoes. */
void SdlNetQueuePredictedFire(uint32_t seq, int missileSlot)
{
    if (nNetFireCount == NET_MAX_FIRES) {
        memmove(astNetFires, astNetFires + 1, (NET_MAX_FIRES - 1) * sizeof(NetFire));
        nNetFireCount--;
    }
    astNetFires[nNetFireCount].seq = seq;
    astNetFires[nNetFireCount].missileSlot = missileSlot;
    nNetFireCount++;
}

int SdlNetTakeEcho(uint32_t seq, int *missileSlot)
{
    int i;

    for (i = 0; i < nNetFireCount; i++) {
        if (astNetFires[i].seq == seq) {
            *missileSlot = astNetFires[i].missileSlot;
            memmove(astNetFires, astNetFires + i + 1,
                    (size_t)(nNetFireCount - i - 1) * sizeof(NetFire));
            nNetFireCount -= i + 1;
            return 1;
        }
    }
    return 0;
}

void SdlNetMarkPredictedMissile(int slot)
{
    if (slot > 0 && slot < NET_SHIP_SLOTS)
        nNetPredictedMissiles |= 1u << slot;
}

int SdlNetTakePredictedMissile(int slot)
{
    if (slot <= 0 || slot >= NET_SHIP_SLOTS || !(nNetPredictedMissiles & (1u << slot)))
        return 0;
    nNetPredictedMissiles &= ~(1u << slot);
    return 1;
}

int SdlNetIsPredictedMissile(int slot)
{
    return slot > 0 && slot < NET_SHIP_SLOTS && (nNetPredictedMissiles & (1u << slot)) != 0;
}

void SdlNetSetHostBodyPilot(int slot)
{
    int pilot = stNetConfig.hostPilot;

    acShipRating[slot] = (signed char)(pilot >= 0 && pilot <= 7 ? pilot : NET_PILOT_ICEMAN);
}

/* ------------------------------------------------------------------ */
/* The game's calls                                                    */

/* Whether the campaign in play has that mission. The game indexes the
 * campaign's info with both numbers: thirteen series of 90 bytes, each with
 * its count of missions (four at most) at +2. */
static int NetMissionExists(uint32_t series, uint32_t mission)
{
    return series >= 1 && series <= 13 && mission < 4 &&
           mission < pMissionCampaignInfo[(series - 1) * 90 + 2];
}

int SdlNetDirectMission(int *series, int *mission)
{
    NetReadConfig();
    if (!stNetConfig.enabled || stNetConfig.mission < 0 || stNetConfig.series < 0)
        return 0;
    /* MIS and SERIES may be a room's host's choice (its lobby's "start"):
     * numbers a campaign can have, and SdlNetFlyDirectMission asks the
     * campaign itself. */
    if (stNetConfig.series < 1 || stNetConfig.series > 13 || stNetConfig.mission > 3) {
        SdlNetLog(0, "series %d mission %d is not a campaign's: not flown", stNetConfig.series,
                  stNetConfig.mission);
        stNetConfig.mission = -1;
        stNetConfig.series = -1;
        return 0;
    }
    if (series != NULL)
        *series = stNetConfig.series;
    if (mission != NULL)
        *mission = stNetConfig.mission;
    return 1;
}

/* A session's MIS and SERIES fly that mission at once, and again after a
 * death, as dosbox3d does. */
int SdlNetFlyDirectMission(int campaign)
{
    if (!SdlNetDirectMission(NULL, NULL))
        return 0;
    /* A throwaway campaign: the player's own autosave is not its to replace. */
    SdlConfigureAutosave(0);
    StartNewCampaign((short)campaign);
    NetApplyPilotNames();
    if (!NetMissionExists((uint32_t)stNetConfig.series, (uint32_t)stNetConfig.mission)) {
        SdlNetLog(0, "this campaign has no series %d mission %d: flying its first",
                  stNetConfig.series, stNetConfig.mission);
        stNetConfig.series = 1;
        stNetConfig.mission = 0;
    }
    stCampaignState.currentSeries = (signed char)stNetConfig.series;
    stCampaignState.currentMission = (signed char)stNetConfig.mission;
    bCampaignStartupMode = 1;
    while (GameFlow() != 0)
        ;
    return 1;
}

int SdlNetBarracks(void)
{
    NetReadConfig();
    NetEnsureSession();
    /* A wingman over TCP tries for 20 s, as dosbox3d's does, or until
     * Escape; then says what it found and plays alone. */
    if (stNetConfig.enabled && !stNetConfig.lobby && stNetConfig.host[0] != '\0' &&
        (nNetRole != NET_ROLE_CLIENT || bNetDead)) {
        double end = SdlNetNowMs() + 20000.0;
        char line[64];

        SDL_snprintf(line, sizeof(line), "Joining %s (Esc: alone)", stNetConfig.host);
        NetShowWait(line);
        for (;;) {
            double until;

            if (nNetRole == NET_ROLE_CLIENT)
                NetEndSession();
            fNetNextTry = 0;
            NetStartSession();
            if ((nNetRole == NET_ROLE_CLIENT && !bNetDead) || NetWaitStopped() ||
                SdlNetNowMs() >= end)
                break;
            until = SdlNetNowMs() + 2000.0;
            while (SdlNetNowMs() < until && !NetWaitStopped())
                NetIdle(NULL, 20);
        }
        NetHideWait();
        if (nNetRole != NET_ROLE_CLIENT && !bNetWaitStopped) {
            SDL_snprintf(line, sizeof(line), "%.20s: %s; flying alone", stNetConfig.host,
                         SdlNetConnectProblem());
            ShowModalMessage("%s", line);
        }
    }
    if (nNetRole == NET_ROLE_SERVER)
        NetServiceClients();
    return stNetConfig.enabled && stNetConfig.mission >= 0 && stNetConfig.series >= 0;
}

static void NetServerMissionStarting(void)
{
    int i;

    /* The room's pages start with the host, on its mission. */
    SdlNetLobbySetMission(stCampaignState.currentSeries, stCampaignState.currentMission);
    SdlNetLobbyStart();
    SdlNetLobbySetFlying(1);
    NetLiven();
    bNetWithinBriefedMission = 1;
    nNetLastMission = stCampaignState.currentMission;
    nNetLastSeries = stCampaignState.currentSeries;
    SdlNetReadTree(abNetBriefingTree);
    /* A host over TCP waits for its wingman to launch too, as dosbox3d's
     * does, or flies on at Escape: a wingman may still join the flight. */
    NetServiceClients();
    if (!stNetConfig.lobby && !NetAnyWingmanComing()) {
        int connected = -1;

        SdlNetNotice("Waiting for a wingman to connect...");
        while (!NetAnyWingmanComing()) {
            if (connected != NetAnyClient()) {
                connected = NetAnyClient();
                NetShowWait(connected ? "Waiting for the wingman to launch (Esc: alone)"
                                      : "Waiting for a wingman (Esc: alone)");
            }
            if (NetWaitStopped())
                break;
            NetServiceClients();
            NetIdle(NULL, 20);
        }
        NetHideWait();
        if (bNetWaitStopped)
            SdlNetLog(1, "flying without a wingman, who may still join");
    }
    for (i = 0; i < NET_SHIP_SLOTS; i++)
        astNetClients[i].leftThisMission = 0;
    NetServiceClients();
    for (i = 0; i < NET_SHIP_SLOTS; i++)
        if (astNetClients[i].stream != NULL && astNetClients[i].greeted &&
            astNetClients[i].requestedBriefing)
            NetSendBriefing(i);
}

/* The host's briefing: its mission and what it brings to it. 0 when this
 * campaign has no such mission. */
static int NetTakeBriefing(const wcnet_ServerSendBriefingStart *briefing)
{
    if (!NetMissionExists(briefing->series_id, briefing->mission_id)) {
        SdlNetLog(0, "the host flies series %u mission %u, which this campaign has not",
                  (unsigned)briefing->series_id, (unsigned)briefing->mission_id);
        return 0;
    }
    if (briefing->has_rocks)
        nNetRocks = (int)briefing->rocks;
    if (briefing->has_wing_bumps)
        nNetWingBumps = (int)briefing->wing_bumps;
    SdlNetWriteTree(briefing->mission_tree_progress);
    bNetHasTree = 0;
    bNetHasFlags = 0;
    stCampaignState.currentMission = (signed char)briefing->mission_id;
    stCampaignState.currentSeries = (signed char)briefing->series_id;
    SdlNetLog(1, "the host flies series %d mission %d", stCampaignState.currentSeries,
              stCampaignState.currentMission);
    return 1;
}

static void NetClientMissionStarting(void)
{
    wcnet_NetworkMessage msg;

    SdlNetLobbySetFlying(1);
    NetLiven();
    bNetWithinBriefedMission = 1;
    bNetRestarted = 1;
    if (bNetDead)
        return;
    memset(&msg, 0, sizeof(msg));
    msg.has_start_briefing_req = true;
    if (SdlNetSend(pNetServer, &msg) != 0) {
        NetDrop("lost the host before the briefing");
        return;
    }
    SdlNetLog(1, "asking the host for the briefing");
    NetShowWait("Waiting for the host (Esc: alone)");
    for (;;) {
        int got = SdlNetPoll(pNetServer, NET_CAT_GAME, &msg);

        if (got < 0 || (got == 0 && NetWaitStopped())) {
            NetHideWait();
            NetDrop(got < 0 ? "lost the host while waiting for the briefing"
                            : "stopped waiting for the host: flying alone");
            return;
        }
        if (got == 0) {
            NetPollClientChat();
            NetIdle(pNetServer, 10);
            continue;
        }
        if (msg.has_briefing_start)
            break;
        SdlNetFreeMessage(&msg);
    }
    NetHideWait();
    nNetEpoch = msg.epoch;
    nNetFrameNumber = msg.frame_number;
    if (!NetTakeBriefing(&msg.briefing_start))
        NetDrop("the host's mission is not one of this campaign's");
    SdlNetFreeMessage(&msg);
}

static void NetFlightStarting(void)
{
    bNetInFlight = 1;
    bNetFrameSeen = 0;
    bNetAloneThisFlight = 0;
    nNetLastWrittenStatus = 0;
}

void SdlNetMissionStarting(void)
{
    NetEnsureSession();
    if (nNetRole == NET_ROLE_SERVER)
        NetServerMissionStarting();
    else if (nNetRole == NET_ROLE_CLIENT)
        NetClientMissionStarting();
    NetFlightStarting();
}


void SdlNetFrameTop(void)
{
    if (!bNetInFlight || nTrainSimActive != 0)
        return;
    fNetLoopAt = SdlNetNowMs();
    if (nNetRole != NET_ROLE_NONE)
        SdlNetFrameRules(NetCallsign());
    bNetFrameSeen = 1;
    if (nNetRole == NET_ROLE_SERVER)
        NetServerExchange(0);
    else if (nNetRole == NET_ROLE_CLIENT && !bNetAloneThisFlight)
        NetClientFrameTop();
}

void SdlNetStatusCheck(void)
{
    if (nNetRole != NET_ROLE_CLIENT || bNetDead || !bNetInFlight || nTrainSimActive != 0)
        return;
    if (nArcadeState == nNetLastWrittenStatus)
        return;
    nNetLastWrittenStatus = nArcadeState;
    if (nArcadeState == ARCADE_STATE_FLYING || bNetOwnMissionOver)
        return;
    SdlNetLog(1, "our flight ended (%d)", nArcadeState);
    NetSendPlayerEnd(nArcadeState, 1);
}

static void NetServerMissionEnded(void)
{
    int i;
    unsigned char flags[16];
    int count;
    wcnet_MissionEnd *end;

    NetLiven();
    bNetWithinBriefedMission = 0;
    if (nArcadeState > ARCADE_STATE_QUIT)
        return;
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        NetClient *c = &astNetClients[i];

        if (c->hasObjectiveFlags) {
            pb_bytes_array_t *bytes = SdlNetBytes(c->objectiveFlags, (size_t)c->objectiveFlagCount);

            SdlNetWriteObjectiveFlags(bytes, 1);
            free(bytes);
        }
    }
    end = &stNetPending.extra.mission_end;
    NetFreeExtra(&stNetPending.extra);
    stNetPending.extra.has_mission_end = true;
    end->has_game_update = true;
    end->game_update = (wcnet_GameState)nArcadeState;
    if (nArcadeState == ARCADE_STATE_LANDED && nPlayerCollisionObject > 0 &&
        nPlayerCollisionObject < NET_SHIP_SLOTS && NetSlotInUse(nPlayerCollisionObject)) {
        end->has_landed_on_plus_one = true;
        end->landed_on_plus_one = (uint32_t)nPlayerCollisionObject + 1;
    }
    SdlNetReadTree(stNetPending.tree);
    end->mission_tree_progress = SdlNetBytes(stNetPending.tree, NET_TREE_SIZE);
    SdlNetReadObjectiveFlags(flags, &count);
    if (count > 0)
        end->objective_flags = SdlNetBytes(flags, (size_t)count);
    NetServerExchange(1);
    /* These endings are not scored: the next mission starts afresh now. */
    if (nArcadeState == ARCADE_STATE_DEAD || nArcadeState == ARCADE_STATE_STRANDED ||
        nArcadeState == ARCADE_STATE_QUIT)
        NetServerReset();
}

static void NetClientMissionEnded(void)
{
    pb_bytes_array_t *bytes;

    NetLiven();
    bNetWithinBriefedMission = 0;
    if (!bNetDead) {
        if (!bNetOwnMissionOver && nArcadeState != ARCADE_STATE_FLYING &&
            nArcadeState != nNetLastWrittenStatus)
            NetSendPlayerEnd(nArcadeState, 0);
        else
            NetSendPlayerEnd(0, 0);
    }
    if (bNetHasTree) {
        bytes = SdlNetBytes(abNetTree, NET_TREE_SIZE);
        SdlNetWriteTree(bytes);
        free(bytes);
    }
    if (bNetHasFlags) {
        bytes = SdlNetBytes(abNetFlags, (size_t)nNetFlagCount);
        SdlNetWriteObjectiveFlags(bytes, 0);
        free(bytes);
    }
    if (nArcadeState == ARCADE_STATE_DEAD || nArcadeState == ARCADE_STATE_STRANDED ||
        nArcadeState == ARCADE_STATE_QUIT)
        NetClientReset();
    nNetLastWrittenStatus = 0;
}

/* A landing that another pilot's ended has no carrier of the game's own
 * landing check, and the landing draws the ship nPlayerCollisionObject
 * names: the mission's home ship then, or any ship that is there. */
static void NetGiveLandingItsCarrier(void)
{
    int slot = nPlayerCollisionObject;
    int i;

    if (nArcadeState != ARCADE_STATE_LANDED ||
        (slot > 0 && slot < NET_SHIP_SLOTS && NetSlotInUse(slot)))
        return;
    slot = find_ship_index(stCurrentMissionHeader.homeMissionShip);
    for (i = 1; i < NET_SHIP_SLOTS && !(slot > 0 && slot < NET_SHIP_SLOTS && NetSlotInUse(slot)); i++)
        slot = i;
    nPlayerCollisionObject = (short)(slot > 0 && slot < NET_SHIP_SLOTS && NetSlotInUse(slot) ? slot : 0);
}

void SdlNetMissionEnded(void)
{
    if (!bNetInFlight)
        return;
    /* Also after a flight finished alone, the host gone. */
    NetLeaderNameRestore();
    NetGiveLandingItsCarrier();
    if (nNetRole == NET_ROLE_SERVER)
        NetServerMissionEnded();
    else if (nNetRole == NET_ROLE_CLIENT && !bNetAloneThisFlight)
        NetClientMissionEnded();
    bNetInFlight = 0;
    bNetFrameSeen = 0;
    bNetAloneThisFlight = 0;
}

void SdlNetVictoryCalc(void)
{
    int i;

    if (nNetRole == NET_ROLE_SERVER) {
        wcnet_NetworkMessage msg;

        NetServerReset();
        memset(&msg, 0, sizeof(msg));
        msg.has_epoch = true;
        msg.epoch = nNetEpoch;
        msg.has_frame_number = true;
        msg.frame_number = 0;
        msg.has_frame = true;
        msg.frame.has_mission_end = true;
        msg.frame.mission_end.has_victory_points_plus_one = true;
        msg.frame.mission_end.victory_points_plus_one =
            (uint32_t)(unsigned short)stCampaignState.seriesScore + 1;
        for (i = 0; i < NET_SHIP_SLOTS; i++)
            if (astNetClients[i].stream != NULL && astNetClients[i].greeted &&
                SdlNetSend(astNetClients[i].stream, &msg) != 0)
                NetDropClient(i, "is gone");
        return;
    }
    if (nNetRole != NET_ROLE_CLIENT)
        return;
    NetClientReset();
    if (nNetVictoryPlusOne == 0 && !bNetDead) {
        double until = SdlNetNowMs() + 1500.0;

        while (nNetVictoryPlusOne == 0 && SdlNetNowMs() < until) {
            wcnet_NetworkMessage msg;
            int got = SdlNetPoll(pNetServer, NET_CAT_GAME, &msg);

            if (got < 0)
                break;
            if (got == 0) {
                NetIdle(pNetServer, 20);
                continue;
            }
            if (msg.has_frame && msg.frame.has_mission_end &&
                msg.frame.mission_end.has_victory_points_plus_one)
                nNetVictoryPlusOne = msg.frame.mission_end.victory_points_plus_one;
            SdlNetFreeMessage(&msg);
        }
    }
    if (nNetVictoryPlusOne != 0) {
        stCampaignState.seriesScore = (short)(nNetVictoryPlusOne - 1);
        SdlNetLog(1, "the host's score: %d", stCampaignState.seriesScore);
    }
    nNetVictoryPlusOne = 0;
}

int SdlNetSessionRunning(void)
{
    return nNetRole != NET_ROLE_NONE;
}

/* A wingman does not pace in the low-latency mode: the host's frames do. */
long SdlNetFrameInterval(long interval)
{
    if (nNetRole == NET_ROLE_SERVER && stNetConfig.fps > 0)
        return 1000 / stNetConfig.fps;
    if (nNetRole == NET_ROLE_CLIENT && SdlNetActive()) {
        if (nNetMode == NET_MODE_LOW)
            return 0;
        if (nNetPaceFps > 0)
            return 1000 / nNetPaceFps;
    }
    return interval;
}

/* WCNET_AUTOKEYS=1, as in dosbox3d, for tests: the briefing and the launch
 * go by without a player, Escape being pressed through them. */
static void NetAutoKeys(double now)
{
    static double next;
    SDL_Event event;

    if (now < next || !bNetInFlight || bNetFrameSeen)
        return;
    next = now + 1500.0;
    memset(&event, 0, sizeof(event));
    event.type = SDL_KEYDOWN;
    event.key.state = SDL_PRESSED;
    event.key.keysym.scancode = SDL_SCANCODE_ESCAPE;
    event.key.keysym.sym = SDLK_ESCAPE;
    SDL_PushEvent(&event);
    event.type = SDL_KEYUP;
    event.key.state = SDL_RELEASED;
    SDL_PushEvent(&event);
}

/* Between the session's own calls, from the event pump: a host takes in
 * guests and their briefing requests on any screen, and chat comes in. */
void SdlNetTick(void)
{
    static double next;
    double now;

    if (nNetRole == NET_ROLE_NONE || bNetWaiting)
        return;
    now = SdlNetNowMs();
    if (stNetConfig.autoKeys)
        NetAutoKeys(now);
    if (now >= next && SdlNetLobbyJoined()) {
        char line[160];

        SdlNetLobbyPoll();
        SdlNetHallPoll();
        while (SdlNetLobbyTakeLine(line, sizeof(line)))
            if (bNetInFlight)
                SdlNetShowChat(NULL, line, -1);
        /* Turned away for its password: its links in the room closed, the
         * room is left and this run flies alone. */
        if (SdlNetLobbyTakeRefusal()) {
            if (nNetRole == NET_ROLE_CLIENT && bNetInFlight)
                bNetAloneThisFlight = 1;
            NetEndSession();
            SdlNetLobbyLeave();
            stNetConfig.enabled = 0;
            return;
        }
    }
    if (now < next)
        return;
    next = now + 50.0;
    bNetWaiting = 1;
    NetPresenceTick();
    if (nNetRole == NET_ROLE_SERVER)
        NetServiceClients();
    else if (!bNetDead)
        NetPollClientChat();
    bNetWaiting = 0;
}

void SdlNetSendChat(const char *text)
{
    wcnet_NetworkMessage msg;
    char callsign[14];
    int i;

    if (nNetRole == NET_ROLE_NONE || text == NULL || *text == '\0')
        return;
    memset(&msg, 0, sizeof(msg));
    strncpy(callsign, NetCallsign(), sizeof(callsign) - 1);
    callsign[sizeof(callsign) - 1] = '\0';
    msg.has_chat = true;
    msg.chat.message = (char *)text;
    msg.chat.callsign = callsign;
    msg.chat.has_ship_id = true;
    if (nNetRole == NET_ROLE_CLIENT) {
        msg.chat.ship_id = (uint32_t)(nNetOwnNet > 0 ? nNetOwnNet : 0);
        if (!bNetDead && SdlNetSend(pNetServer, &msg) != 0)
            NetDrop("lost the host");
        return;
    }
    msg.chat.ship_id = 0;
    for (i = 0; i < NET_SHIP_SLOTS; i++)
        if (astNetClients[i].stream != NULL && astNetClients[i].greeted &&
            SdlNetSend(astNetClients[i].stream, &msg) != 0)
            NetDropClient(i, "is gone");
}

void SdlNetSetRocks(int mode)
{
    if (mode == nNetRocks)
        return;
    nNetRocks = mode;
    if (nNetRole == NET_ROLE_SERVER && bNetInFlight) {
        stNetPending.extra.has_rocks = true;
        stNetPending.extra.rocks = (uint32_t)mode;
    }
    if (bNetInFlight)
        SdlNetApplyRocks(mode);
}

void SdlNetSetWingBumps(int harmless)
{
    if (harmless == nNetWingBumps)
        return;
    nNetWingBumps = harmless;
    if (nNetRole == NET_ROLE_SERVER && bNetInFlight) {
        stNetPending.extra.has_wing_bumps = true;
        stNetPending.extra.wing_bumps = (uint32_t)harmless;
    }
    SdlNetNotice(harmless ? "Wing bumps are harmless" : "Wing bumps do the game's damage");
}

/* The host's exchange mode; 0, auto, keeps low latency here. */
void SdlNetSetMode(int mode)
{
    int wanted = mode == NET_MODE_HIGH ? NET_MODE_HIGH : NET_MODE_LOW;

    stNetConfig.mode = mode;
    if (wanted == nNetMode)
        return;
    nNetMode = wanted;
    if (nNetRole == NET_ROLE_SERVER && bNetWithinBriefedMission) {
        stNetPending.extra.has_mode = true;
        stNetPending.extra.mode = (uint32_t)wanted;
    }
    SdlNetNotice(wanted == NET_MODE_HIGH ? "High-latency mode" : "Low-latency mode");
}

void SdlNetQuit(void)
{
    NetEndSession();
}

#ifdef SDL_NET_TESTING
/* tests/net_fuzz.c: messages taken as the session takes them in flight, with
 * no link. FROMCLIENT: this machine hosts and the messages are those of the
 * guest that flies slot 1. Otherwise it is the wingman whose ship the host
 * calls 1, and the messages are the host's. */
void SdlNetTestBegin(int fromClient)
{
    int i;

    bNetInFlight = 1;
    bNetFrameSeen = 1;
    if (fromClient) {
        nNetRole = NET_ROLE_SERVER;
        astNetClients[1].inMission = 1;
        return;
    }
    nNetRole = NET_ROLE_CLIENT;
    nNetOwnNet = 1;
    NetResetEntities();
    /* The host's ships where ours stand: its own in our wingman's slot. */
    anNetToLocal[0] = 1;
    for (i = 2; i < NET_SHIP_SLOTS; i++)
        anNetToLocal[i] = i;
}

void SdlNetTestMessage(wcnet_NetworkMessage *msg)
{
    if (nNetRole == NET_ROLE_SERVER) {
        if (msg->has_frame) {
            NetMergeClientFrame(1, &msg->frame, ++nNetFrameNumber);
            NetRunClientEvents();
        }
        return;
    }
    if (msg->has_briefing_start) {
        int series = stCampaignState.currentSeries;
        int mission = stCampaignState.currentMission;

        /* The flight in progress stays the harness's. */
        NetTakeBriefing(&msg->briefing_start);
        stCampaignState.currentSeries = (signed char)series;
        stCampaignState.currentMission = (signed char)mission;
    }
    if (msg->has_game)
        NetApplyStartState(msg);
    if (msg->has_frame) {
        NetApplyFrame(&msg->frame, 1, 1);
        NetApplyPendingHealth();
        NetRunServerEvents();
        if (msg->frame.has_mission_end)
            NetClientMissionEnded();
    }
}

void SdlNetTestEnd(void)
{
    if (nNetRole == NET_ROLE_SERVER)
        NetServerReset();
    else
        NetClientReset();
    memset(&astNetClients[1], 0, sizeof(astNetClients[1]));
    NetResetPending();
    nNetRole = NET_ROLE_NONE;
    nNetOwnNet = -1;
    bNetInFlight = 0;
    bNetFrameSeen = 0;
}
#endif
