/* Wing Commander II's state as dosbox3d's protocol carries it. Positions,
 * health and a gun's record have WC2.EXE's widths and layouts already. */
#include "game.h"
#include "wc2/wc2_internal.h"

#include <stdlib.h>
#include <string.h>

static void NetReadVector(const FixedVector *v, wcnet_Vector *out)
{
    out->x = v->x;
    out->y = v->y;
    out->z = v->z;
}

static void NetWriteVector(const wcnet_Vector *v, FixedVector *out)
{
    out->x = v->x;
    out->y = v->y;
    out->z = v->z;
}

void SdlNetReadLocation(int slot, wcnet_Location *loc)
{
    memset(loc, 0, sizeof(*loc));
    loc->has_pos = true;
    loc->pos.x = g_aShipPosition[slot].x;
    loc->pos.y = g_aShipPosition[slot].y;
    loc->pos.z = g_aShipPosition[slot].z;
    loc->has_vel = true;
    NetReadVector(&g_aShipVelocity[slot], &loc->vel);
    loc->has_right = true;
    NetReadVector(&g_aShipRightVector[slot], &loc->right);
    loc->has_up = true;
    NetReadVector(&g_aShipUpVector[slot], &loc->up);
    loc->has_fore = true;
    NetReadVector(&g_aShipForwardVector[slot], &loc->fore);
    loc->has_set_speed = true;
    loc->set_speed = (uint32_t)g_anShipSpeed[slot];
}

void SdlNetWriteLocation(const wcnet_Location *loc, int slot)
{
    if (slot < 0 || slot >= SPACE_OBJECT_COUNT)
        return;
    if (loc->has_pos) {
        g_aShipPosition[slot].x = loc->pos.x;
        g_aShipPosition[slot].y = loc->pos.y;
        g_aShipPosition[slot].z = loc->pos.z;
    }
    if (loc->has_vel)
        NetWriteVector(&loc->vel, &g_aShipVelocity[slot]);
    if (loc->has_right && loc->has_up && loc->has_fore) {
        NetWriteVector(&loc->right, &g_aShipRightVector[slot]);
        NetWriteVector(&loc->up, &g_aShipUpVector[slot]);
        NetWriteVector(&loc->fore, &g_aShipForwardVector[slot]);
    }
    /* A set speed is a ship's own, in 256ths: the game divides by sums of
     * it, which a number near the top of 32 bits brings to zero. */
    if (loc->has_set_speed && loc->set_speed <= NET_SPEED_MOST)
        g_anShipSpeed[slot] = (int)loc->set_speed;
}

void SdlNetReadHealth(int slot, NetHealth *health)
{
    memset(health, 0, sizeof(*health));
    health->shield[0] = g_aasShipShield[slot][0];
    health->shield[1] = g_aasShipShield[slot][1];
    health->shieldMax[0] = g_aasShipMaximumShield[slot][0];
    health->shieldMax[1] = g_aasShipMaximumShield[slot][1];
    memcpy(health->armor, g_aasShipArmor[slot], sizeof(health->armor));
    health->damagePoints = g_asObjectDamage[slot];
    health->coreHp = (unsigned char)g_acPilotHitPoints[slot];
    health->hullCounter = (unsigned char)g_acShipDamage[slot];
    health->pilot = (unsigned char)g_acShipPortrait[slot];
    health->gunDamage = (unsigned char)g_acShipComputerDamage[slot];
    health->engineFlag = (unsigned char)g_acShipCommunicator[slot];
    health->gunEnergy = g_asShipWeaponEnergy[slot];
}

void SdlNetWriteHealth(int slot, const NetHealth *health, int keepPilot)
{
    if (slot < 0 || slot >= NET_SHIP_SLOTS)
        return;
    g_aasShipShield[slot][0] = health->shield[0];
    g_aasShipShield[slot][1] = health->shield[1];
    g_aasShipMaximumShield[slot][0] = health->shieldMax[0];
    g_aasShipMaximumShield[slot][1] = health->shieldMax[1];
    memcpy(g_aasShipArmor[slot], health->armor, sizeof(health->armor));
    g_asObjectDamage[slot] = health->damagePoints;
    g_acPilotHitPoints[slot] = (signed char)health->coreHp;
    g_acShipDamage[slot] = (signed char)health->hullCounter;
    if (!keepPilot && SdlNetRatingValid(health->pilot))
        g_acShipPortrait[slot] = (signed char)health->pilot;
    g_acShipComputerDamage[slot] = (signed char)health->gunDamage;
    g_acShipCommunicator[slot] = (signed char)health->engineFlag;
    g_asShipWeaponEnergy[slot] = health->gunEnergy;
}

/* A ship's pilot as the wire carries it (its portrait: the face on the
 * comms, the pilot's file), a byte: none (-1) or one of the pilots. */
int SdlNetRatingValid(uint32_t rating)
{
    return rating == 0xFF || rating < 0x80;
}

/* dosbox3d takes a snapshot only with all eight of its array entries. */
int SdlNetParseHealth(const wcnet_ShipHealth *wire, NetHealth *health)
{
    int i;

    if (wire->shield_count != 2 || wire->shield_max_count != 2 ||
        wire->armor_count != 4)
        return 0;
    memset(health, 0, sizeof(*health));
    for (i = 0; i < 2; i++) {
        health->shield[i] = (short)wire->shield[i];
        health->shieldMax[i] = (short)wire->shield_max[i];
    }
    for (i = 0; i < 4; i++)
        health->armor[i] = (short)wire->armor[i];
    health->damagePoints = (short)wire->damage_points;
    health->coreHp = (unsigned char)wire->core_hp;
    health->hullCounter = (unsigned char)wire->hull_counter;
    health->pilot = (unsigned char)wire->state_byte;
    health->gunDamage = (unsigned char)wire->gun_damage;
    health->engineFlag = (unsigned char)wire->engine_flag;
    health->gunEnergy = (short)wire->gun_energy;
    return 1;
}

void SdlNetBindHealth(wcnet_ShipHealth *wire, NetHealthStore *store)
{
    wire->shield = &store->values[0];
    wire->shield_count = 2;
    wire->shield_max = &store->values[2];
    wire->shield_max_count = 2;
    wire->armor = &store->values[4];
    wire->armor_count = 4;
}

void SdlNetFillHealth(wcnet_ShipHealth *wire, NetHealthStore *store, const NetHealth *health)
{
    int i;

    memset(wire, 0, sizeof(*wire));
    for (i = 0; i < 2; i++) {
        store->values[i] = health->shield[i];
        store->values[2 + i] = health->shieldMax[i];
    }
    for (i = 0; i < 4; i++)
        store->values[4 + i] = health->armor[i];
    SdlNetBindHealth(wire, store);
    wire->has_damage_points = true;
    wire->damage_points = health->damagePoints;
    wire->has_core_hp = true;
    wire->core_hp = health->coreHp;
    wire->has_hull_counter = true;
    wire->hull_counter = health->hullCounter;
    wire->has_state_byte = true;
    wire->state_byte = health->pilot;
    wire->has_gun_damage = true;
    wire->gun_damage = health->gunDamage;
    wire->has_engine_flag = true;
    wire->engine_flag = health->engineFlag;
    wire->has_gun_energy = true;
    wire->gun_energy = health->gunEnergy;
}

static ShipWeaponSlot *NetGunSlot(int slot, int gun)
{
    return &((ShipWeaponSlot *)&g_aShipWeapons[slot][1])[gun];
}

/* A gun's record as WC2.EXE keeps it: type word, mount offset, disabled
 * byte, the weapon's object data. */
void SdlNetReadGun(int slot, int gun, NetGunStore *store, int *guns)
{
    memcpy(store->bytes, NetGunSlot(slot, gun), sizeof(ShipWeaponSlot));
    store->size = sizeof(ShipWeaponSlot);
    *guns = (signed char)g_aShipWeapons[slot][0];
}

/* Whether a gun record and its count are the game's to take: any bytes
 * arrive. fire_weapon makes an object of the record's type and indexes
 * g_aObjectTypeData with its weapon's data, and the game loops over the
 * count. */
int SdlNetGunValid(const pb_bytes_array_t *record, uint32_t guns)
{
    ShipWeaponSlot weapon;
    int objectClass;

    if (record == NULL || record->size != sizeof(ShipWeaponSlot) || guns > NET_GUN_SLOTS)
        return 0;
    memcpy(&weapon, record->bytes, sizeof(weapon));
    if (weapon.weaponType < 0 || weapon.weaponType >= OBJECT_DATA_COUNT)
        return 0;
    if (weapon.type == 0x0c)
        return 1;
    if (weapon.type < 0 || weapon.type >= OBJECT_DATA_COUNT)
        return 0;
    objectClass = g_aObjectTypeData[weapon.weaponType].objectClass;
    return objectClass == OBJECT_CLASS_PROJECTILE || objectClass == OBJECT_CLASS_MISSILE ||
           objectClass == OBJECT_CLASS_MINE;
}

/* A gun of a ship's own: the record goes in, and the count may fall to the
 * sender's but not grow past the ship's. */
void SdlNetWriteGun(int slot, int gun, const pb_bytes_array_t *record, int guns)
{
    if (slot < 0 || slot >= NET_SHIP_SLOTS || g_aeObjectClass[slot] < OBJECT_CLASS_SHIP ||
        guns < 0 || guns > (signed char)g_aShipWeapons[slot][0] ||
        !SdlNetGunValid(record, (uint32_t)guns) || gun < 0 || gun >= guns)
        return;
    memcpy(NetGunSlot(slot, gun), record->bytes, sizeof(ShipWeaponSlot));
    g_aShipWeapons[slot][0] = (unsigned char)guns;
}

/* WC1's mission tree and objective flags: WC2's campaign record carries
 * what its story needs (SdlNetReadCampaign), so these are empty. */
void SdlNetReadTree(unsigned char tree[NET_TREE_SIZE])
{
    memset(tree, 0, NET_TREE_SIZE);
}

void SdlNetWriteTree(const pb_bytes_array_t *tree)
{
    (void)tree;
}

int SdlNetObjectiveCount(void)
{
    return 0;
}

void SdlNetReadObjectiveFlags(unsigned char *flags, int *count)
{
    (void)flags;
    *count = 0;
}

void SdlNetWriteObjectiveFlags(const pb_bytes_array_t *flags, int merge)
{
    (void)flags;
    (void)merge;
}

/* A bytes field for an outgoing message; free it with free(). */
pb_bytes_array_t *SdlNetBytes(const void *data, size_t size)
{
    pb_bytes_array_t *bytes = (pb_bytes_array_t *)malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(size));

    if (bytes != NULL) {
        bytes->size = (pb_size_t)size;
        if (size != 0)
            memcpy(bytes->bytes, data, size);
    }
    return bytes;
}
