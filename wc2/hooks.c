/* The session's word on the game's own calls, as dosbox3d's hooks give it:
 * the host owns the NPCs and their spawns, removals, AI and damage; each
 * human owns their own ship's damage. A hook that returns 1 has handled the
 * call, and the game returns *result instead of running it. */
#include "game.h"
#include "net/net.h"
#include "wc2/wc2_internal.h"

#include <math.h>
#include <SDL.h>
#include <string.h>

#define NET_FAR_KM 16000

static int bNetPassThrough;
static int bNetSpawnAgain;
static int bNetApplyingReport;
static uint32_t nNetNextFireSeq;

int SdlNetApplyingReport(void)
{
    return bNetApplyingReport;
}

void SdlNetSetApplyingReport(int applying)
{
    bNetApplyingReport = applying;
}

/* The next call of a hooked function runs as the game's own. */
static int NetPassThrough(void)
{
    if (!bNetPassThrough)
        return 0;
    bNetPassThrough = 0;
    return 1;
}

/* (WC2's g_nTrainSimActive is the autopilot's travel and the death
 * sequence, not a simulator: the session runs through both.) */
static int NetHooked(void)
{
    return SdlNetActive() && SdlNetInFlight();
}

static int NetInUse(int slot)
{
    return slot >= 0 && slot < SPACE_OBJECT_COUNT && g_aeObjectClass[slot] != OBJECT_CLASS_NULL;
}

/* A rock, a mine or a mine's blast of this machine's own. */
static int NetLocalHazard(int source)
{
    int parent = SdlNetTopLevelParent(source);

    return parent >= NET_SHIP_SLOTS && parent <= SPACE_LAST_MOVING_OBJECT && NetInUse(parent);
}

static int NetOwnBolt(int source)
{
    return NetInUse(source) && g_aeObjectClass[source] == OBJECT_CLASS_PROJECTILE &&
           SdlNetTopLevelParent(source) == 0;
}

static void NetReportHit(int victim, short damage, const FixedVector *direction, int ourGuns)
{
    wcnet_Event *event;
    int net = SdlNetToNet(victim);

    if (net < 0)
        return;
    event = SdlNetQueueEvent(NULL, NULL);
    if (event == NULL)
        return;
    event->has_damage = true;
    event->damage.has_ship_id = true;
    event->damage.ship_id = (uint32_t)net;
    event->damage.has_quantity = true;
    event->damage.quantity = (uint32_t)(unsigned short)damage;
    if (ourGuns) {
        event->damage.has_shooter = true;
        event->damage.shooter = (uint32_t)SdlNetOwnNet();
    }
    event->damage.has_pos = true;
    event->damage.pos.x = direction->x;
    event->damage.pos.y = direction->y;
    event->damage.pos.z = direction->z;
}

int SdlNetDamage(short attacker, short victim, short *damage, const FixedVector *direction,
                 int *result)
{
    int index;
    int shooter;
    wcnet_Event *event;
    NetHealthStore *store;
    NetHealth health;

    if (NetPassThrough())
        return 0;
    /* Soft rocks barely scratch a player's own ship. */
    if (victim == 0 && attacker >= 0 && NetInUse(attacker) &&
        g_aeObjectClass[attacker] == OBJECT_CLASS_ASTEROID && SdlNetSessionRunning() &&
        SdlNetRocksMode() == NET_ROCKS_SOFT) {
        int soft = *damage / 16;

        *damage = (short)(soft < 1 ? 1 : soft > 80 ? 80 : soft);
    }
    if (!NetHooked())
        return 0;
    if (SdlNetWingBumpsHarmless() && attacker >= 0 && NetInUse(attacker) &&
        g_aeObjectClass[attacker] >= OBJECT_CLASS_SHIP && SdlNetIsPlayerSlot(attacker) &&
        SdlNetIsPlayerSlot(victim)) {
        *result = 0;
        return 1;
    }
    /* No machine damages another human's ship. */
    if (SdlNetIsRemotePlayerSlot(victim)) {
        *result = 0;
        return 1;
    }
    if (SdlNetReplaying() && !bNetApplyingReport)
        return 0;
    /* A gunner's ship is the leader's, which fares as the host says, and
     * nothing touches a drone. */
    if (victim == 0 && SdlNetRole() == NET_ROLE_CLIENT && SdlNetSeat() != 0) {
        *result = 0;
        return 1;
    }
    if (victim == 0 || victim < 0 || victim >= NET_SHIP_SLOTS)
        return 0;
    if (SdlNetRole() == NET_ROLE_CLIENT) {
        if (*damage != 0 && NetInUse(victim) && g_aeObjectClass[victim] >= OBJECT_CLASS_SHIP) {
            if (attacker >= 0 && NetLocalHazard(attacker))
                NetReportHit(victim, *damage, direction, 0);
            else if (attacker >= 0 && NetOwnBolt(attacker))
                NetReportHit(victim, *damage, direction, 1);
        }
        *result = 0;
        return 1;
    }
    /* The host: a wingman's bolt here is for show, the wingman reports its
     * own hits. */
    if (!bNetApplyingReport && attacker >= 0 && NetInUse(attacker) &&
        g_aeObjectClass[attacker] == OBJECT_CLASS_PROJECTILE &&
        SdlNetIsRemotePlayerSlot(SdlNetTopLevelParent(attacker))) {
        *result = 0;
        return 1;
    }
    event = SdlNetQueueEvent(NULL, NULL);
    if (event == NULL)
        return 0;
    index = SdlNetQueuedEventCount() - 1;
    event->has_damage = true;
    event->damage.has_ship_id = true;
    event->damage.ship_id = (uint32_t)victim;
    shooter = attacker >= 0 ? SdlNetShipBehind(attacker) : -1;
    if (shooter >= 0) {
        event->damage.has_shooter = true;
        event->damage.shooter = (uint32_t)shooter;
    }
    event->damage.has_quantity = true;
    event->damage.quantity = (uint32_t)(unsigned short)*damage;
    event->damage.has_pos = true;
    event->damage.pos.x = direction->x;
    event->damage.pos.y = direction->y;
    event->damage.pos.z = direction->z;
    bNetPassThrough = 1;
    *result = inflict_damage(attacker, victim, *damage, direction);
    bNetPassThrough = 0;
    /* The victim's state just after the hit: the protocol's rev 2. */
    event = SdlNetQueuedEvent(index, &store);
    if (event != NULL && NetInUse(victim)) {
        SdlNetReadHealth(victim, &health);
        event->damage.has_result = true;
        SdlNetFillHealth(&event->damage.result, store, &health);
    }
    return 1;
}

static void NetQueueDespawn(int victim, int attacker, int exploded)
{
    wcnet_Event *event = SdlNetQueueEvent(NULL, NULL);
    int shooter;

    if (event == NULL)
        return;
    event->has_despawn = true;
    event->despawn.has_ship_id = true;
    event->despawn.ship_id = (uint32_t)victim;
    if (exploded) {
        event->despawn.has_explode = true;
        event->despawn.explode = 1;
        event->despawn.has_destroyed = true;
        event->despawn.destroyed = true;
        shooter = attacker >= 0 ? SdlNetShipBehind(attacker) : -1;
        if (shooter >= 0) {
            event->despawn.has_shooter = true;
            event->despawn.shooter = (uint32_t)shooter;
        }
    }
}

int SdlNetExplode(short attacker, short victim, int *result)
{
    if (NetPassThrough() || !NetHooked())
        return 0;
    if (victim < 0 || victim >= NET_SHIP_SLOTS || !NetInUse(victim))
        return 0;
    if (SdlNetIsRemotePlayerSlot(victim) || SdlNetHoldingExplosions()) {
        *result = 0;
        return 1;
    }
    if (SdlNetReplaying() || victim == 0)
        return 0;
    if (SdlNetRole() == NET_ROLE_CLIENT) {
        if (SdlNetBeforeFirstFrame())
            return 0;
        if (SdlNetIsPredictedMissile(victim)) {
            SdlNetUnmapLocal(victim);
            return 0;
        }
        *result = 0;
        return 1;
    }
    /* The host's roll decides; only a ship actually destroyed goes out. */
    bNetPassThrough = 1;
    *result = explode(attacker, victim);
    bNetPassThrough = 0;
    if (*result == 1)
        NetQueueDespawn(victim, attacker, 1);
    return 1;
}

int SdlNetRemoveObject(short obj)
{
    if (!NetHooked() || obj < 0 || obj >= NET_SHIP_SLOTS || !NetInUse(obj))
        return 0;
    if (SdlNetIsRemotePlayerSlot(obj))
        return 1;
    if (SdlNetReplaying() || obj == 0)
        return 0;
    if (SdlNetRole() == NET_ROLE_CLIENT) {
        if (SdlNetBeforeFirstFrame())
            return 0;
        if (SdlNetTakePredictedMissile(obj)) {
            SdlNetUnmapLocal(obj);
            return 0;
        }
        return 1;
    }
    NetQueueDespawn(obj, -1, 0);
    SdlNetOnDespawned(obj);
    return 0;
}

int SdlNetFireWeapon(short obj, short weapon, int *result)
{
    NetGunStore record;
    int guns;
    int target;
    int missile;

    if (NetPassThrough() || !NetHooked() || SdlNetReplaying())
        return 0;
    if (SdlNetRole() == NET_ROLE_CLIENT) {
        /* A gunner fires the turrets, and a drone nothing. */
        if (obj != 0 || SdlNetSeat() != 0 || SdlNetCinematic() ||
            SdlNetFreeTemporarySlots() < 5) {
            *result = -1;
            return 1;
        }
    } else if (SdlNetIsRemotePlayerSlot(obj)) {
        *result = -1;
        return 1;
    }
    if (obj < 0 || obj >= NET_SHIP_SLOTS || !NetInUse(obj))
        return 0;
    target = g_acShipTarget[obj];
    SdlNetReadGun(obj, weapon, &record, &guns);
    missile = SdlNetFireGun(obj, weapon, result);
    if (SdlNetRole() == NET_ROLE_CLIENT) {
        uint32_t seq = ++nNetNextFireSeq;

        SdlNetQueuePredictedFire(seq, missile);
        if (missile >= 0)
            SdlNetMarkPredictedMissile(missile);
        SdlNetQueueFire(obj, weapon, -1, 1, seq, &record, guns, target);
        return 1;
    }
    SdlNetQueueFire(obj, weapon, missile, 0, 0, &record, guns, target);
    return 1;
}

int SdlNetInitShip(short missionShip, short navPoint, short *result)
{
    wcnet_Event *event;
    int slot;

    if (NetPassThrough())
        return 0;
    if (SdlNetIsField(missionShip)) {
        if (SdlNetSessionRunning() && SdlNetRocksMode() == NET_ROCKS_OFF) {
            *result = -1;
            return 1;
        }
        return 0;
    }
    if (!NetHooked() || SdlNetReplaying() || missionShip < 0)
        return 0;
    if (SdlNetRole() == NET_ROLE_CLIENT || SdlNetMissionShipLeftOut(missionShip)) {
        *result = -1;
        return 1;
    }
    bNetPassThrough = 1;
    slot = init_ship(missionShip, navPoint);
    bNetPassThrough = 0;
    *result = (short)slot;
    event = SdlNetQueueEvent(NULL, NULL);
    if (event == NULL)
        return 1;
    event->has_spawn = true;
    event->spawn.has_mission_ship_id = true;
    event->spawn.mission_ship_id = (uint32_t)missionShip;
    event->spawn.has_situation_id = true;
    event->spawn.situation_id = (uint32_t)navPoint;
    if (bNetSpawnAgain) {
        event->spawn.has_again = true;
        event->spawn.again = true;
    }
    if (slot >= 1 && slot < NET_SHIP_SLOTS && NetInUse(slot)) {
        event->spawn.has_ship_id = true;
        event->spawn.ship_id = (uint32_t)slot;
        SdlNetOnSpawned(&event->spawn);
    }
    return 1;
}

/* A second ship of a mission ship already flying, a seat for a third pilot:
 * the game refuses one it finds in its table, so its entries are hidden. */
int SdlNetSpawnAgain(int missionShip, int navPoint)
{
    short hidden[NET_SHIP_SLOTS];
    int slot;
    int i;

    for (i = 0; i < NET_SHIP_SLOTS; i++) {
        hidden[i] = g_asShipMissionIndex[i];
        if (NetInUse(i) && g_asShipMissionIndex[i] == missionShip)
            g_asShipMissionIndex[i] = -1;
    }
    bNetSpawnAgain = 1;
    slot = init_ship((short)missionShip, (short)navPoint);
    bNetSpawnAgain = 0;
    for (i = 0; i < NET_SHIP_SLOTS; i++)
        if (i != slot && g_asShipMissionIndex[i] == -1 && hidden[i] != -1)
            g_asShipMissionIndex[i] = hidden[i];
    return slot;
}

/* A wingman keeps the ship types its live ships need: a nav point's setup
 * here would otherwise drop the shapes of ships the host still has. */
int SdlNetSkipSphereShapes(const MissionNavPoint *navPoint)
{
    int entry;

    if (!NetHooked() || SdlNetRole() != NET_ROLE_CLIENT || SdlNetLoadingShipTypes())
        return 0;
    for (entry = 1; entry < 4; entry++) {
        int type = g_aObjectResourceSlots[entry].resourceType;
        int slot;

        if (type == -1 || navPoint->preloadObjectTypes[0] == type ||
            navPoint->preloadObjectTypes[1] == type || navPoint->preloadObjectTypes[2] == type)
            continue;
        for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
            int ms = g_asShipMissionIndex[slot];

            if (NetInUse(slot) && g_aeObjectClass[slot] >= OBJECT_CLASS_SHIP && ms >= 0 &&
                ms < MISSION_SHIP_COUNT && !SdlNetIsField(ms) &&
                (int)g_aMissionShips[ms].type == type)
                return 1;
        }
    }
    return 0;
}

/* A human's ship is flown by its human alone: on a wingman's machine the
 * host's too, which would fly in formation there. */
int SdlNetSkipIntelligence(short obj)
{
    return NetHooked() && SdlNetIsRemotePlayerSlot(obj);
}

/* A wingman's ships take their set speed from the host. */
int SdlNetSkipApproachSpeed(short ship)
{
    if (!NetHooked())
        return 0;
    return SdlNetRole() == NET_ROLE_CLIENT || SdlNetIsRemotePlayerSlot(ship);
}

static int NetEnemy(int slot)
{
    return slot > 0 && slot < NET_SHIP_SLOTS && NetInUse(slot) &&
           g_aeObjectClass[slot] >= OBJECT_CLASS_SHIP && !SdlNetIsRemotePlayerSlot(slot) &&
           g_asShipSide[slot] != g_asShipSide[0];
}

static double NetKmBetween(int a, int b)
{
    double dx = (double)g_aShipPosition[a].x - g_aShipPosition[b].x;
    double dy = (double)g_aShipPosition[a].y - g_aShipPosition[b].y;
    double dz = (double)g_aShipPosition[a].z - g_aShipPosition[b].z;

    return sqrt(dx * dx + dy * dy + dz * dz) / 256.0;
}

static double NetNearestHumanKm(int obj, int *human)
{
    double best = 1e30;
    int slot;

    *human = -1;
    for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
        double km;

        if (!NetInUse(slot) || !SdlNetIsPlayerSlot(slot))
            continue;
        km = NetKmBetween(obj, slot);
        if (km < best) {
            best = km;
            *human = slot;
        }
    }
    return best;
}

/* The host keeps the one far enemy nearest a wingman, which the game would
 * remove for being far from the host's own ship. */
int SdlNetKeepFarShip(short obj)
{
    double keep;
    double near;
    int human;
    int other;

    if (!NetHooked() || SdlNetRole() != NET_ROLE_SERVER)
        return 0;
    keep = SdlNetKeepNearKm();
    if (keep <= 0 || !NetEnemy(obj))
        return 0;
    near = NetNearestHumanKm(obj, &human);
    if (near > keep)
        return 0;
    for (other = 1; other < NET_SHIP_SLOTS; other++) {
        double otherNear;
        int otherHuman;

        if (other == obj || !NetEnemy(other) || NetKmBetween(other, 0) <= NET_FAR_KM)
            continue;
        otherNear = NetNearestHumanKm(other, &otherHuman);
        if (otherNear <= keep && (otherNear < near || (otherNear == near && other < obj)))
            return 0;
    }
    return 1;
}

/* The game's own lines from a human's ship are not shown. */
int SdlNetSkipCommMessage(short obj)
{
    return NetHooked() && SdlNetRole() == NET_ROLE_CLIENT && SdlNetIsRemotePlayerSlot(obj);
}

/* Only the host engages the autopilot. */
int SdlNetAutopilotAllowed(void)
{
    return !NetHooked() || SdlNetRole() != NET_ROLE_CLIENT;
}

void SdlNetAutopilotBegin(int view, int obj, short frames)
{
    wcnet_Event *event;

    if (!NetHooked() || SdlNetRole() != NET_ROLE_SERVER || SdlNetReplaying())
        return;
    event = SdlNetQueueEvent(NULL, NULL);
    if (event == NULL)
        return;
    event->has_autopiloting = true;
    event->autopiloting.has_cam_ship_type = true;
    event->autopiloting.cam_ship_type = (uint32_t)view;
    event->autopiloting.has_cam_mode = true;
    event->autopiloting.cam_mode = (uint32_t)obj;
    event->autopiloting.has_duration = true;
    event->autopiloting.duration = (uint32_t)frames;
    SdlNetFlushNow();
    SdlNetQuietLinks();
}

void SdlNetAutopilotFinished(void)
{
    wcnet_Event *event;

    if (!NetHooked() || SdlNetRole() != NET_ROLE_SERVER)
        return;
    event = SdlNetQueueEvent(NULL, NULL);
    if (event == NULL)
        return;
    event->has_autopiloting = true;
    event->autopiloting.has_finish_camera = true;
    event->autopiloting.finish_camera = true;
    SdlNetFlushNow();
    SdlNetQuietLinks();
}

/* WCCAPHULL, 1 to 10, multiplies capital ships' hulls, as in dosbox3d: on
 * every machine of a game alike, since it does not travel. */
static int nNetCapHull = -1;
static short asNetOriginalHull[OBJECT_DATA_COUNT];
static unsigned char abNetHullSaved[OBJECT_DATA_COUNT];

static int NetCapHull(void)
{
    if (nNetCapHull < 0) {
        const char *env = SDL_getenv("WCCAPHULL");

        nNetCapHull = env != NULL ? SDL_atoi(env) : 1;
        if (nNetCapHull < 1 || nNetCapHull > 10)
            nNetCapHull = 1;
    }
    return nNetCapHull;
}

static void NetCapHullTick(void)
{
    int slot;
    int factor = NetCapHull();

    if (factor == 1)
        return;
    for (slot = 0; slot < NET_SHIP_SLOTS; slot++) {
        int type;
        int hull;

        if (!NetInUse(slot) || g_aeObjectClass[slot] != OBJECT_CLASS_CAPITAL_SHIP)
            continue;
        type = (int)g_acObjectType[slot];
        if (type < 0 || type >= OBJECT_DATA_COUNT)
            continue;
        if (!abNetHullSaved[type]) {
            asNetOriginalHull[type] = g_aObjectTypeData[type].damageCapacity;
            abNetHullSaved[type] = 1;
        }
        hull = asNetOriginalHull[type] * factor;
        g_aObjectTypeData[type].damageCapacity = (short)(hull > 0x7fff ? 0x7fff : hull);
    }
}

/* A capital ship's wreck burns as long as its own hull says: a quarter of
 * it, and what Explosion adds for its blast. */
short SdlNetWreckTime(int type, short time)
{
    if (type < 0 || type >= OBJECT_DATA_COUNT || !abNetHullSaved[type])
        return time;
    return (short)((asNetOriginalHull[type] >> 2) +
                   (time - (g_aObjectTypeData[type].damageCapacity >> 2)));
}

/* At every frame top: a callsign with CHEAT in it flies invulnerable (on its
 * own machine), and capital ships take WCCAPHULL. */
void SdlNetFrameRules(const char *callsign)
{
    static int cheat = -1;

    if (cheat < 0 && callsign != NULL) {
        char upper[16];
        int i;

        for (i = 0; i < 15 && callsign[i] != '\0'; i++)
            upper[i] = (char)SDL_toupper((unsigned char)callsign[i]);
        upper[i] = '\0';
        cheat = SDL_strstr(upper, "CHEAT") != NULL;
    }
    if (cheat > 0)
        g_bPlayerDamageEnabled = 0;
    NetCapHullTick();
}

/* A gunner's turret shot: the camera's orientation, its place off the
 * ship and the barrels, for the host to fire it from its ship (dosbox3d's
 * Event.turret). The bolts here are for the eye. */
void SdlNetTurretShot(void)
{
    wcnet_Event *event;

    if (!NetHooked() || SdlNetReplaying() || SdlNetRole() != NET_ROLE_CLIENT ||
        SdlNetSeat() != 2)
        return;
    event = SdlNetQueueEvent(NULL, NULL);
    if (event == NULL)
        return;
    event->has_turret = true;
    event->turret.has_right = true;
    event->turret.right.x = g_aShipRightVector[EYE_OBJECT].x;
    event->turret.right.y = g_aShipRightVector[EYE_OBJECT].y;
    event->turret.right.z = g_aShipRightVector[EYE_OBJECT].z;
    event->turret.has_up = true;
    event->turret.up.x = g_aShipUpVector[EYE_OBJECT].x;
    event->turret.up.y = g_aShipUpVector[EYE_OBJECT].y;
    event->turret.up.z = g_aShipUpVector[EYE_OBJECT].z;
    event->turret.has_fore = true;
    event->turret.fore.x = g_aShipForwardVector[EYE_OBJECT].x;
    event->turret.fore.y = g_aShipForwardVector[EYE_OBJECT].y;
    event->turret.fore.z = g_aShipForwardVector[EYE_OBJECT].z;
    event->turret.has_offset = true;
    event->turret.offset.x = g_aShipPosition[EYE_OBJECT].x - g_aShipPosition[0].x;
    event->turret.offset.y = g_aShipPosition[EYE_OBJECT].y - g_aShipPosition[0].y;
    event->turret.offset.z = g_aShipPosition[EYE_OBJECT].z - g_aShipPosition[0].z;
    event->turret.has_barrels = true;
    event->turret.barrels = (uint32_t)g_8_nGunDisplaySlot;
}

/* The host fires a gunner's shot from its own ship: the camera stands
 * where the gunner's stood, with energy and no cooldown, for the call, and
 * the host's own are put back. The bolts and their hits are the host's
 * ship's. */
void SdlNetFireTurretFor(const wcnet_TurretFire *shot)
{
    FixedVector right = g_aShipRightVector[EYE_OBJECT];
    FixedVector up = g_aShipUpVector[EYE_OBJECT];
    FixedVector fore = g_aShipForwardVector[EYE_OBJECT];
    FixedVector position = g_aShipPosition[EYE_OBJECT];
    short barrels = g_8_nGunDisplaySlot;
    short energy = g_1_nGunShowEnergyPercent;
    short *cooldown = SdlTargetCameraGunCooldown();
    short savedCooldown = *cooldown;

    if (!NetHooked() || !NetInUse(0) || !shot->has_right || !shot->has_up || !shot->has_fore ||
        shot->barrels > 1)
        return;
    g_aShipRightVector[EYE_OBJECT].x = shot->right.x;
    g_aShipRightVector[EYE_OBJECT].y = shot->right.y;
    g_aShipRightVector[EYE_OBJECT].z = shot->right.z;
    g_aShipUpVector[EYE_OBJECT].x = shot->up.x;
    g_aShipUpVector[EYE_OBJECT].y = shot->up.y;
    g_aShipUpVector[EYE_OBJECT].z = shot->up.z;
    g_aShipForwardVector[EYE_OBJECT].x = shot->fore.x;
    g_aShipForwardVector[EYE_OBJECT].y = shot->fore.y;
    g_aShipForwardVector[EYE_OBJECT].z = shot->fore.z;
    g_aShipPosition[EYE_OBJECT] = g_aShipPosition[0];
    if (shot->has_offset) {
        g_aShipPosition[EYE_OBJECT].x += shot->offset.x;
        g_aShipPosition[EYE_OBJECT].y += shot->offset.y;
        g_aShipPosition[EYE_OBJECT].z += shot->offset.z;
    }
    g_8_nGunDisplaySlot = (short)shot->barrels;
    g_1_nGunShowEnergyPercent = 100;
    *cooldown = 0;
    SdlNetSetReplaying(1);
    FireTargetCameraGuns();
    SdlNetSetReplaying(0);
    g_aShipRightVector[EYE_OBJECT] = right;
    g_aShipUpVector[EYE_OBJECT] = up;
    g_aShipForwardVector[EYE_OBJECT] = fore;
    g_aShipPosition[EYE_OBJECT] = position;
    g_8_nGunDisplaySlot = barrels;
    g_1_nGunShowEnergyPercent = energy;
    *cooldown = savedCooldown;
}

/* The stealth fighters' cloaks are the host's AI's: its calls go to the
 * wingmen, whose own are left out (they play the host's). */
int SdlNetCloak(short ship, int on)
{
    wcnet_Event *event;
    int net;

    if (!NetHooked() || SdlNetReplaying() || ship < 1 || ship >= NET_SHIP_SLOTS)
        return 0;
    if (SdlNetRole() == NET_ROLE_CLIENT)
        return 1;
    if (g_anShipCloakState[ship] == (on ? 1 : 0) || (net = SdlNetToNet(ship)) < 0)
        return 0;
    event = SdlNetQueueEvent(NULL, NULL);
    if (event != NULL) {
        event->has_cloak = true;
        event->cloak.has_ship_id = true;
        event->cloak.ship_id = (uint32_t)net;
        event->cloak.has_on = true;
        event->cloak.on = on != 0;
    }
    return 0;
}

/* shipId -1: a line of the room's lobby, logged there already. */
void SdlNetShowChat(const char *callsign, const char *text, int shipId)
{
    static char line[0x60];
    char *character;

    if (callsign != NULL && strlen(callsign) > 1 && strcmp(callsign, "BLUEHAIR") != 0)
        SDL_snprintf(line, sizeof(line), "%s: %s", callsign, text);
    else
        SDL_snprintf(line, sizeof(line), "%s", text);
    /* Another player's bytes: the HUD's font and the log take printable
     * ASCII, as the game's own lines are. */
    for (character = line; *character != '\0'; character++)
        if (*character < ' ' || *character > '~')
            *character = '?';
    if (shipId >= 0)
        SdlNetLog(1, "chat: %s", line);
    if (SdlNetInFlight())
        SetHudMessageText(line, g_cYellowColour, 0x50);
}
