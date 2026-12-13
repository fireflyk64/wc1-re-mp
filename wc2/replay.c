/* Events from the other side, played into this machine's game as dosbox3d
 * plays them: spawns, shots, hits, removals and the autopilot's fly-by. */
#include "game.h"
#include "net/net.h"
#include "wc2/wc2_internal.h"

#include <string.h>

static int bNetHoldExplosions;
static int bNetLoadingShipTypes;
static int bNetCinematic;
static int bNetFlyByPlayed;
static int bNetDecided;
/* A gunner's turret view when the host's autopilot began (-1: none). */
static int nNetTurretView = -1;

int SdlNetHoldingExplosions(void)
{
    return bNetHoldExplosions;
}

int SdlNetLoadingShipTypes(void)
{
    return bNetLoadingShipTypes;
}

int SdlNetCinematic(void)
{
    return bNetCinematic;
}

int SdlNetOutcomeDecided(void)
{
    return bNetDecided;
}

/* A pass over what the host has sent since our last frame. */
void SdlNetStartReplays(void)
{
    bNetFlyByPlayed = 0;
}

void SdlNetResetReplays(void)
{
    bNetHoldExplosions = 0;
    bNetLoadingShipTypes = 0;
    bNetCinematic = 0;
    bNetFlyByPlayed = 0;
    bNetDecided = 0;
}

static int NetInUse(int slot)
{
    return slot >= 0 && slot < SPACE_OBJECT_COUNT && g_aeObjectClass[slot] != OBJECT_CLASS_NULL;
}

/* A ship, which alone has guns: what it fires is owned by it, and a ship is
 * owned by nothing, so the_creator's walk up the owners ends. */
static int NetIsShip(int slot)
{
    return slot >= 0 && slot < NET_SHIP_SLOTS && NetInUse(slot) &&
           g_aeObjectClass[slot] >= OBJECT_CLASS_SHIP;
}

/* An asteroid or a mine field: init_ship's object types 5 and 6. */
int SdlNetIsField(int missionShip)
{
    int type;

    if (missionShip < 0 || missionShip >= MISSION_SHIP_COUNT)
        return 0;
    type = g_aMissionShips[missionShip].objectType;
    return type == 5 || type == 6;
}

/* A record the game builds no ship from: a field, or a world object (a
 * station's part, a beacon) that init_ship places at its nav point. */
static int NetIsWorldObject(int missionShip)
{
    int type = g_aMissionShips[missionShip].objectType;

    return type == 5 || type == 6 || type == 0x3d || type == 0x2c;
}

/* The object at the top of an object's owners: a bolt's ship, a missile's
 * launcher. WC2 has no walk of its own (WC1's the_creator); a ship owns
 * itself or nothing, and the walk stops at either. */
int SdlNetTopLevelParent(int obj)
{
    int steps;

    if (obj < 0 || obj >= SPACE_OBJECT_COUNT)
        return -1;
    for (steps = 0; steps < SPACE_OBJECT_COUNT; steps++) {
        int owner = g_acObjectOwner[obj];

        if (owner < 0 || owner >= SPACE_OBJECT_COUNT || owner == obj)
            return obj;
        obj = owner;
    }
    return obj;
}

/* The network id of the ship behind a hit or a kill: a missile's or a bolt's
 * owner; none for a rock or a mine. */
int SdlNetShipBehind(int obj)
{
    int parent = SdlNetTopLevelParent(obj);

    if (parent < 0 || parent >= NET_SHIP_SLOTS)
        return -1;
    return SdlNetToNet(parent);
}

int SdlNetFreeTemporarySlots(void)
{
    int slot;
    int free = 0;

    for (slot = 10; slot <= SPACE_LAST_MOVING_OBJECT; slot++)
        if (g_aeObjectClass[slot] == OBJECT_CLASS_NULL)
            free++;
    return free;
}

/* A bolt of that ship still flying, so that a replayed hit sounds as one. */
static int NetFindBoltOf(int ship)
{
    int slot;

    for (slot = 10; slot <= SPACE_LAST_MOVING_OBJECT; slot++)
        if (g_aeObjectClass[slot] == OBJECT_CLASS_PROJECTILE && g_acObjectOwner[slot] == ship)
            return slot;
    return -1;
}

static int NetTypeLoaded(int type)
{
    int i;

    for (i = 0; i < 5; i++)
        if (g_aObjectResourceSlots[i].resourceType == type)
            return 1;
    return 0;
}

/* Loads the ship types of the nav point record that names a mission ship,
 * before its spawn replays, so that the ship is drawn. */
static void NetLoadShipTypes(const wcnet_Spawn *spawn)
{
    int ms = (int)spawn->mission_ship_id;
    int nav = (int)spawn->situation_id;
    int type;
    int k;

    if (ms < 0 || ms >= MISSION_SHIP_COUNT || nav < 0 || nav >= MISSION_NAV_POINT_COUNT ||
        SdlNetIsField(ms))
        return;
    type = (int)g_aMissionShips[ms].type;
    if (type < 0 || NetTypeLoaded(type))
        return;
    for (k = 0; nav + k < MISSION_NAV_POINT_COUNT; k++) {
        MissionNavPoint *record = &g_aMissionNavPoints[nav + k];
        int i;

        if (k > 0 && record->type != k + 1 && record->type != -1)
            break;
        for (i = 0; i < 10; i++) {
            if (record->missionShips[i] == ms) {
                bNetLoadingShipTypes = 1;
                new_sphere_shapes(record);
                bNetLoadingShipTypes = 0;
                if (!NetTypeLoaded(type))
                    SdlNetLog(2, "the type of mission ship %d is still not loaded", ms);
                return;
            }
        }
    }
}

static void NetReplaySpawn(const wcnet_Spawn *spawn)
{
    short hidden[NET_SHIP_SLOTS];
    int ms = (int)spawn->mission_ship_id;
    int slot;
    int i;

    int nav;

    if (!spawn->has_mission_ship_id)
        return;
    /* init_ship indexes the mission's ships and nav points with them; a
     * ship of the player's wing comes with none (0xffff), which only a ship
     * takes. */
    nav = spawn->situation_id == 0xffff ? -1 : (int)spawn->situation_id;
    if (spawn->mission_ship_id >= MISSION_SHIP_COUNT || nav >= MISSION_NAV_POINT_COUNT ||
        (spawn->situation_id > 0xffff) || (nav < 0 && NetIsWorldObject(ms))) {
        SdlNetLog(1, "dropped the spawn of mission ship %u at nav point %u",
                  (unsigned)spawn->mission_ship_id, (unsigned)spawn->situation_id);
        return;
    }
    /* The host's ships at a nav point this game has not set up yet: it
     * sets it up first (its own spawns there are refused, as all are), so
     * that the nav point's ship types are loaded and its leftovers gone. */
    if (nav >= 0 && nav != g_nCurrentNavPoint) {
        SdlNetLog(2, "setting up nav point %d for the host's spawns (ours was %d)", nav,
                  g_nCurrentNavPoint);
        set_up_action_sphere((short)nav);
    }
    NetLoadShipTypes(spawn);
    /* A second ship of a mission ship already in a slot: the game refuses one
     * it finds, so its entry is hidden for the call. */
    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        hidden[i] = g_asShipMissionIndex[i];
        if (spawn->again && NetInUse(i) && g_asShipMissionIndex[i] == ms)
            g_asShipMissionIndex[i] = -1;
    }
    SdlNetSetReplaying(1);
    slot = init_ship((short)ms, (short)nav);
    SdlNetSetReplaying(0);
    for (i = 0; i < NET_SHIP_SLOTS; i++)
        if (g_asShipMissionIndex[i] == -1 && hidden[i] != -1 && i != slot)
            g_asShipMissionIndex[i] = hidden[i];
    if (slot < 1 || slot >= NET_SHIP_SLOTS || !NetInUse(slot) || !spawn->has_ship_id)
        return;
    SdlNetRecordSpawn((int)spawn->ship_id, slot);
    SdlNetTakePredictedMissile(slot);
    if ((int)spawn->ship_id == SdlNetOwnNet())
        SdlNetSetHostBodyPilot(slot);
    else if (spawn->has_pilot && SdlNetRatingValid(spawn->pilot))
        g_acShipPortrait[slot] = (signed char)spawn->pilot;
}

static void NetApplyLock(int shooter, const wcnet_WeaponFire *fire)
{
    int target = -1;

    if (fire->has_target) {
        int local = SdlNetToLocal((int)fire->target);

        /* A lock is on a ship: the AI reads its side and its maneuver from
         * tables of the ship slots. */
        if (local != NET_INVALID_SLOT && local < NET_SHIP_SLOTS && NetInUse(local))
            target = local;
    }
    g_acShipTarget[shooter] = (signed char)target;
}

/* Fires a gun through the game and returns the missile slot it made, or -1. */
int SdlNetFireGun(int shooter, int gun, int *result)
{
    enum ObjectClass before[NET_SHIP_SLOTS];
    int slot;
    int replaying = SdlNetReplaying();

    for (slot = 0; slot < NET_SHIP_SLOTS; slot++)
        before[slot] = g_aeObjectClass[slot];
    SdlNetSetReplaying(1);
    *result = fire_weapon((short)shooter, (short)gun);
    SdlNetSetReplaying(replaying);
    for (slot = 1; slot < NET_SHIP_SLOTS; slot++)
        if (before[slot] == OBJECT_CLASS_NULL && g_aeObjectClass[slot] != OBJECT_CLASS_NULL)
            return slot;
    return -1;
}

/* The fire event of a shot this machine's game has just made. */
void SdlNetQueueFire(int shooter, int gun, int missile, int hasSeq, uint32_t seq,
                     const NetGunStore *record, int guns, int target)
{
    NetGunStore *store;
    wcnet_Event *event = SdlNetQueueEvent(NULL, &store);

    if (event == NULL)
        return;
    event->has_fire = true;
    event->fire.has_gun_id = true;
    event->fire.gun_id = (uint32_t)gun;
    event->fire.has_shooter = true;
    event->fire.shooter = (uint32_t)SdlNetToNet(shooter);
    if (missile >= 0 && SdlNetToNet(missile) >= 0) {
        event->fire.has_ship_id = true;
        event->fire.ship_id = (uint32_t)SdlNetToNet(missile);
    }
    if (hasSeq) {
        event->fire.has_client_seq = true;
        event->fire.client_seq = seq;
    }
    if (target >= 0) {
        int net = SdlNetToNet(target);

        if (net >= 0) {
            event->fire.has_target = true;
            event->fire.target = (uint32_t)net;
        }
    }
    *store = *record;
    event->fire.has_guns = true;
    event->fire.guns = (uint32_t)guns;
}

/* Whether fire_weapon can take a shot: the gun is one of the shooter's, by
 * the count that comes with its record or else by the shooter's own. The
 * count does not grow: the slots past it hold no gun, and the AI fires every
 * slot the count takes in. */
static int NetFireValid(int shooter, const wcnet_WeaponFire *fire, int hasRecord)
{
    int own = (signed char)g_aShipWeapons[shooter][0];
    uint32_t count = own > 0 ? (uint32_t)own : 0;
    uint32_t guns = hasRecord ? fire->guns : count;

    if (hasRecord && !SdlNetGunValid(fire->gun, fire->guns))
        return 0;
    return guns <= count && guns <= NET_GUN_SLOTS && fire->gun_id < guns;
}

static void NetReplayFire(const wcnet_WeaponFire *fire, int fromClient)
{
    int shooter;
    int gun;
    int hasRecord = fire->gun != NULL && fire->gun->size == sizeof(ShipWeaponSlot);
    int missile;
    int result;

    if (!fire->has_shooter)
        return;
    shooter = SdlNetToLocal((int)fire->shooter);
    if (!fromClient && (int)fire->shooter == SdlNetOwnNet()) {
        int predicted;

        /* The echo of our own shot: only its missile is new to us. */
        if (fire->has_client_seq && SdlNetTakeEcho(fire->client_seq, &predicted) &&
            predicted >= 0 && fire->has_ship_id)
            SdlNetRecordSpawn((int)fire->ship_id, predicted);
        return;
    }
    if (shooter == NET_INVALID_SLOT || !NetIsShip(shooter) || SdlNetFreeTemporarySlots() < 5)
        return;
    if (!NetFireValid(shooter, fire, hasRecord)) {
        SdlNetLog(1, "dropped a shot of slot %d: gun %u of %u", shooter,
                  (unsigned)fire->gun_id, (unsigned)fire->guns);
        return;
    }
    gun = (int)fire->gun_id;
    SdlNetLog(3, "replay fire of slot %d gun %d", shooter, gun);
    NetApplyLock(shooter, fire);
    if (hasRecord)
        SdlNetWriteGun(shooter, gun, fire->gun, (int)fire->guns);
    missile = SdlNetFireGun(shooter, gun, &result);
    if (fromClient) {
        NetGunStore record;
        int guns;

        /* The other wingmen get the record as it was before the shot (a
         * missile leaves the table when it flies), checked above. */
        SdlNetReadGun(shooter, gun, &record, &guns);
        if (hasRecord) {
            record.size = fire->gun->size;
            memcpy(record.bytes, fire->gun->bytes, fire->gun->size);
            guns = (int)fire->guns;
        }
        SdlNetQueueFire(shooter, gun, missile, fire->has_client_seq, fire->client_seq,
                        &record, guns, g_acShipTarget[shooter]);
        return;
    }
    if (missile >= 0) {
        SdlNetTakePredictedMissile(missile);
        if (fire->has_ship_id)
            SdlNetRecordSpawn((int)fire->ship_id, missile);
    }
}

static void NetReplayDamage(const wcnet_Damage *damage, int fromClient)
{
    FixedVector direction;
    NetHealth health;
    int target;
    int source = -1;
    int hasResult;

    if (!damage->has_ship_id)
        return;
    target = SdlNetToLocal((int)damage->ship_id);
    if (target == NET_INVALID_SLOT || !NetInUse(target) || SdlNetIsPlayerSlot(target))
        return;
    if (fromClient && (target >= NET_SHIP_SLOTS || g_aeObjectClass[target] < OBJECT_CLASS_SHIP))
        return;
    /* A ship-class object takes the hit on shields and armor, which only
     * the ship slots have. */
    if (target >= NET_SHIP_SLOTS && g_aeObjectClass[target] >= OBJECT_CLASS_SHIP)
        return;
    if (damage->has_shooter) {
        int shooter = SdlNetToLocal((int)damage->shooter);

        /* A shooter that has gone since leaves the hit without one. */
        if (shooter != NET_INVALID_SLOT && NetInUse(shooter)) {
            int bolt = NetFindBoltOf(shooter);

            source = bolt != -1 ? bolt : shooter;
        }
    }
    /* WC2's inflict_damage reads the attacker's owner unguarded: a hit with
     * no shooter comes from the ship itself, which owns nothing. */
    if (source < 0)
        source = target;
    direction.x = 0;
    direction.y = 0;
    direction.z = 256;
    if (damage->has_pos) {
        direction.x = damage->pos.x;
        direction.y = damage->pos.y;
        direction.z = damage->pos.z;
    }
    if (fromClient) {
        /* A wingman's hit on a ship the host owns: the host's hooks
         * broadcast what comes of it. */
        SdlNetSetApplyingReport(1);
        inflict_damage((short)source, (short)target, (short)damage->quantity, &direction);
        SdlNetSetApplyingReport(0);
        return;
    }
    hasResult = damage->has_result && target < NET_SHIP_SLOTS &&
                SdlNetParseHealth(&damage->result, &health);
    SdlNetLog(3, "replay damage to slot %d qty %u%s", target, damage->quantity,
              hasResult ? " with the host's result" : "");
    /* With the host's result, the hit plays for its effects and any
     * explosion waits for the host's Despawn. */
    bNetHoldExplosions = hasResult;
    SdlNetSetReplaying(1);
    inflict_damage((short)source, (short)target, (short)damage->quantity, &direction);
    SdlNetSetReplaying(0);
    bNetHoldExplosions = 0;
    if (hasResult)
        SdlNetWriteHealth(target, &health, 0);
}

static void NetReplayDespawn(const wcnet_Despawn *despawn)
{
    int slot;
    int source = -1;

    if (!despawn->has_ship_id)
        return;
    slot = SdlNetToLocal((int)despawn->ship_id);
    if (slot == NET_INVALID_SLOT || !NetInUse(slot) || SdlNetIsPlayerSlot(slot))
        return;
    if (despawn->has_shooter) {
        source = SdlNetToLocal((int)despawn->shooter);
        if (source == NET_INVALID_SLOT || !NetInUse(source))
            source = -1;
    }
    SdlNetLog(3, "replay despawn of slot %d%s%s", slot,
              despawn->has_explode && despawn->explode ? ", exploding" : "",
              despawn->has_destroyed ? (despawn->destroyed ? ", destroyed" : ", survived") : "");
    SdlNetSetReplaying(1);
    if (despawn->has_explode && despawn->explode != 0) {
        if (!despawn->has_destroyed) {
            explode((short)source, (short)slot);
        } else if (despawn->destroyed) {
            bNetDecided = 1;
            explode((short)source, (short)slot);
            bNetDecided = 0;
        }
    } else {
        remove_object((short)slot);
        SdlNetRecordDespawn((int)despawn->ship_id);
    }
    SdlNetSetReplaying(0);
    SdlNetTakePredictedMissile(slot);
}

/* The fly-by's camera: the autopilot's view on a ship that is there, for no
 * longer than NET_FLYBY_FRAMES. An autopilot plays one, so a pass over the
 * host's events plays one at most: more would hold this game in them. */
static void NetReplayAutopilot(const wcnet_AutoPilotEvent *autopilot)
{
    uint32_t frames = autopilot->duration;

    if (!autopilot->finish_camera &&
        (bNetFlyByPlayed || autopilot->cam_ship_type != NET_FLYBY_VIEW ||
         autopilot->cam_mode >= SPACE_OBJECT_COUNT || !NetInUse((int)autopilot->cam_mode))) {
        SdlNetLog(1, "dropped a fly-by: view %u of slot %u%s", (unsigned)autopilot->cam_ship_type,
                  (unsigned)autopilot->cam_mode, bNetFlyByPlayed ? ", after another" : "");
        return;
    }
    if (frames > NET_FLYBY_FRAMES)
        frames = NET_FLYBY_FRAMES;
    bNetCinematic = 1;
    if (autopilot->finish_camera) {
        visit_the_cinema(0, 0, 0);
        /* An autopilot puts every view back to the pilot's: a gunner sits in
         * its turret again, by the call its F2..F4 key makes. */
        if (nNetTurretView > 0 && SdlNetSeat() == 2)
            new_view(nNetTurretView, 0);
        nNetTurretView = -1;
    } else {
        /* The views of a Broadsword's turrets 0, 1 and 2: F4, F2, F3. */
        static const int views[3] = {3, 2, 1};

        nNetTurretView = g_nCurrentView == 4 && g_9_nTargetCameraOverlayMode >= 0 &&
                                 g_9_nTargetCameraOverlayMode < 3
                             ? views[g_9_nTargetCameraOverlayMode] : -1;
        bNetFlyByPlayed = 1;
        visit_the_cinema((int)autopilot->cam_ship_type, (int)autopilot->cam_mode,
                         (short)frames);
    }
    bNetCinematic = 0;
}

/* The host's AI cloaked or uncloaked a ship: the game's own call, as the
 * host's made it. A wingman's own AI asks nothing (SdlNetCloak). */
static void NetReplayCloak(const wcnet_Cloak *cloak)
{
    int slot;

    if (!cloak->has_ship_id)
        return;
    slot = SdlNetToLocal((int)cloak->ship_id);
    if (slot == NET_INVALID_SLOT || slot < 1 || slot >= NET_SHIP_SLOTS || !NetIsShip(slot) ||
        SdlNetIsPlayerSlot(slot) || g_anShipCloakState[slot] == 2)
        return;
    SdlNetSetReplaying(1);
    if (cloak->on)
        BeginShipCloak((short)slot);
    else
        ResetShipCloakState((short)slot);
    SdlNetSetReplaying(0);
}

void SdlNetReplayEvent(const wcnet_Event *event, int fromClient)
{
    if (fromClient) {
        if (event->has_fire)
            NetReplayFire(&event->fire, 1);
        else if (event->has_damage)
            NetReplayDamage(&event->damage, 1);
        return;
    }
    if (event->has_spawn)
        NetReplaySpawn(&event->spawn);
    if (event->has_fire)
        NetReplayFire(&event->fire, 0);
    if (event->has_damage)
        NetReplayDamage(&event->damage, 0);
    if (event->has_despawn)
        NetReplayDespawn(&event->despawn);
    if (event->has_autopiloting)
        NetReplayAutopilot(&event->autopiloting);
    if (event->has_cloak)
        NetReplayCloak(&event->cloak);
}

/* Rocks off clears the fields; on again restores those of the nav point. */
void SdlNetApplyRocks(int mode)
{
    MissionNavPoint *nav;
    int i;

    if (mode == NET_ROCKS_OFF) {
        remove_all_hazards();
        g_nHazardFieldCount = 0;
        return;
    }
    if (g_nHazardFieldCount != 0 || g_nCurrentNavPoint < 0 ||
        g_nCurrentNavPoint >= MISSION_NAV_POINT_COUNT)
        return;
    nav = &g_aMissionNavPoints[g_nCurrentNavPoint];
    SdlNetSetReplaying(1);
    for (i = 0; i < 10; i++)
        if (nav->missionShips[i] != -1 && SdlNetIsField(nav->missionShips[i]))
            init_ship(nav->missionShips[i], g_nCurrentNavPoint);
    SdlNetSetReplaying(0);
}
