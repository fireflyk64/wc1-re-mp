/* Checks the nanopb codec of net/wc1.proto against libprotobuf: each
   message of wc1_vectors.h decodes from the bytes DOSBox sends, and encodes to
   libprotobuf's bytes but for repeated numbers, which nanopb always packs.
   Built with NET_CODEC_WC2, the same of wc2/wc2.proto and wc2_vectors.h,
   Wing Commander II's messages. */
#include <stdio.h>
#include <string.h>

#include <pb_decode.h>
#include <pb_encode.h>

#ifdef NET_CODEC_WC2
#include "wc2/wc2.pb.h"
#include "wc2_vectors.h"
#define NET_CODEC_NAME "WC2 net codec"
#else
#include "net/wc1.pb.h"
#include "wc1_vectors.h"
#define NET_CODEC_NAME "net codec"
#endif

static int nFailures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("  %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            nFailures++; \
        } \
    } while (0)

static int Decode(const unsigned char *data, size_t size, wcnet_NetworkMessage *msg)
{
    pb_istream_t in = pb_istream_from_buffer(data, size);

    memset(msg, 0, sizeof(*msg));
    if (!pb_decode(&in, wcnet_NetworkMessage_fields, msg)) {
        printf("  decode: %s\n", PB_GET_ERROR(&in));
        return 0;
    }
    return 1;
}

static const wcnet_NetworkMessage *Find(const char *name, wcnet_NetworkMessage *msg)
{
    size_t i;

    for (i = 0; i < sizeof(kVectors) / sizeof(kVectors[0]); i++) {
        if (strcmp(kVectors[i].name, name) == 0 &&
            Decode(kVectors[i].data, kVectors[i].size, msg)) {
            return msg;
        }
    }
    printf("  no vector %s\n", name);
    nFailures++;
    return NULL;
}

static void CheckRoundTrips(void)
{
    static unsigned char buffer[65536];
    size_t i;

    for (i = 0; i < sizeof(kVectors) / sizeof(kVectors[0]); i++) {
        wcnet_NetworkMessage msg;
        pb_ostream_t out = pb_ostream_from_buffer(buffer, sizeof(buffer));
        int same;

        if (!Decode(kVectors[i].data, kVectors[i].size, &msg)) {
            printf("  %s does not decode\n", kVectors[i].name);
            nFailures++;
            continue;
        }
        if (!pb_encode(&out, wcnet_NetworkMessage_fields, &msg)) {
            printf("  %s does not encode: %s\n", kVectors[i].name, PB_GET_ERROR(&out));
            nFailures++;
        } else if (!kVectors[i].foreign) {
            same = out.bytes_written == kVectors[i].packedSize &&
                   memcmp(buffer, kVectors[i].packed, out.bytes_written) == 0;
            if (!same) {
                printf("  %s encodes to other bytes (%u, libprotobuf %u)\n",
                       kVectors[i].name, (unsigned)out.bytes_written,
                       (unsigned)kVectors[i].packedSize);
                nFailures++;
            }
        }
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
}

#ifdef NET_CODEC_WC2
static void CheckValues(void)
{
    wcnet_NetworkMessage msg;
    const wcnet_Frame *frame;

    if (Find("connect", &msg)) {
        CHECK(msg.has_connect && strcmp(msg.connect.callsign, "Maniac") == 0);
        CHECK(msg.connect.has_protocol && msg.connect.protocol == 2);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("briefing_start", &msg)) {
        CHECK(msg.epoch == 3 && msg.frame_number == 41 && msg.has_briefing_start);
        CHECK(msg.briefing_start.series_id == 3 && msg.briefing_start.mission_id == 2);
        CHECK(msg.briefing_start.has_wing_bumps && msg.briefing_start.wing_bumps == 1);
        CHECK(msg.briefing_start.campaign_state != NULL && msg.briefing_start.campaign_state->size == 32);
        CHECK(msg.briefing_start.campaign_state->bytes[0] == 16 &&
              msg.briefing_start.campaign_state->bytes[28] == 32);
        CHECK(msg.briefing_start.mission_tree_progress->size == 3);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("foreign_briefing", &msg)) {
        CHECK(msg.briefing_start.series_id == 1 && msg.briefing_start.campaign_state->size == 2);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("start_view", &msg)) {
        CHECK(msg.has_game && msg.game.assigned_player_id == 1 && msg.game.seat == 1);
        CHECK(msg.game.has_start_view && msg.game.start_view == 3);
        CHECK(msg.game.starting_state.humans_count == 2 && msg.game.starting_state.wing_bumps == 1);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("turret", &msg)) {
        frame = &msg.frame;
        CHECK(frame->event_count == 1 && frame->event[0].has_turret);
        CHECK(frame->event[0].turret.up.y == -181 && frame->event[0].turret.offset.x == -12);
        CHECK(frame->event[0].turret.barrels == 1);
        CHECK(frame->has_manned_turret && frame->manned_turret == 2 && frame->ack == 9);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("cloak", &msg)) {
        frame = &msg.frame;
        CHECK(frame->event_count == 2 && frame->event[0].has_cloak);
        CHECK(frame->event[0].cloak.ship_id == 5 && frame->event[0].cloak.on);
        CHECK(frame->event[1].cloak.has_on && !frame->event[1].cloak.on);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("copilot", &msg)) {
        frame = &msg.frame;
        CHECK(frame->event_count == 2 && frame->event[0].has_copilot);
        CHECK(frame->event[0].copilot.action == wcnet_Copilot_Action_GUNS_TO_WEAKEST);
        CHECK(frame->event[1].copilot.action == wcnet_Copilot_Action_SPEED_DOWN);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("scene", &msg)) {
        CHECK(msg.has_in_flight_scene && msg.in_flight_scene.scene == 3 && msg.epoch == 2);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("mission_end", &msg)) {
        CHECK(msg.frame.has_mission_end);
        CHECK(msg.frame.mission_end.game_update == wcnet_GameState_EndCarrier);
        CHECK(msg.frame.mission_end.campaign_state->size == 8);
        CHECK(msg.frame.mission_end.landed_on_plus_one == 2);
        CHECK(msg.frame.mission_end.objective_flags->size == 3);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("player_end", &msg)) {
        CHECK(msg.frame.has_player_end && msg.frame.player_end.state == wcnet_GameState_EndEject);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("foreign_presence", &msg)) {
        CHECK(msg.has_presence && msg.presence.player == 1 && msg.presence.has_paused);
        CHECK(!msg.presence.paused && strcmp(msg.presence.callsign, "Hobbes") == 0);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("foreign_restart", &msg)) {
        CHECK(msg.epoch == 4 && !msg.has_frame && !msg.has_briefing_start);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("foreign_update", &msg)) {
        CHECK(msg.frame.update_count == 1 && msg.frame.update[0].ship_id == 3);
        CHECK(msg.frame.update[0].loc.pos.z == 7);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
}
#else
static void CheckValues(void)
{
    wcnet_NetworkMessage msg;
    const wcnet_Frame *frame;
    const wcnet_Damage *damage;

    if (Find("connect", &msg)) {
        CHECK(msg.has_connect && strcmp(msg.connect.callsign, "Maniac") == 0);
        CHECK(msg.connect.has_protocol && msg.connect.protocol == 2);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("start_state", &msg)) {
        CHECK(msg.epoch == 1 && msg.frame_number == 7);
        CHECK(msg.has_game && msg.game.assigned_player_id == 1 && msg.game.fps == 30);
        frame = &msg.game.starting_state;
        CHECK(frame->update_count == 2 && frame->humans_count == 2 && frame->humans[1] == 1);
        CHECK(frame->update[0].loc.pos.x == -1000000);
        CHECK(frame->update[0].loc.pos.z == 2147483647);
        CHECK(frame->update[0].loc.up.y == -181);
        CHECK((int)frame->update[0].loc.set_speed == -100);
        CHECK(frame->update[1].has_health && frame->update[1].health.armor_count == 4);
        CHECK(frame->update[1].health.damage_points == -3);
        CHECK(frame->update[1].health.engine_flag == 255);
        CHECK(frame->event_count == 2 && frame->event[0].spawn.seed == 0xDEADBEEFu);
        CHECK(frame->event[1].spawn.has_again && frame->event[1].spawn.again);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("client_frame", &msg)) {
        frame = &msg.frame;
        CHECK(frame->event[0].has_fire && frame->event[0].fire.gun->size == 5);
        CHECK(frame->event[0].fire.gun->bytes[0] == 2 && frame->event[0].fire.guns == 4);
        CHECK(frame->event[1].has_damage && !frame->event[1].damage.has_seed);
        CHECK(frame->event[1].damage.pos.z == 256);
        CHECK(frame->ack == 7 && frame->ack_delay == 12 && frame->fps == 29);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("server_frame", &msg)) {
        frame = &msg.frame;
        damage = &frame->event[0].damage;
        CHECK(damage->has_result && damage->result.shield_count == 2);
        CHECK(damage->result.shield[1] == 80 && damage->result.gun_energy == -7);
        CHECK(frame->event[1].despawn.has_destroyed && frame->event[1].despawn.destroyed);
        CHECK(!frame->event[2].despawn.has_explode);
        CHECK(frame->event_count == 6 && frame->event[4].autopiloting.duration == 3);
        CHECK(frame->event[5].autopiloting.finish_camera);
        CHECK(frame->has_mode && frame->mode == 2 && frame->humans_count == 3);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("mission_end", &msg)) {
        CHECK(msg.frame.has_mission_end);
        CHECK(msg.frame.mission_end.game_update == wcnet_GameState_EndLand);
        CHECK(msg.frame.mission_end.mission_tree_progress->size == 152);
        CHECK(msg.frame.mission_end.objective_flags->size == 3);
        CHECK(msg.frame.mission_end.landed_on_plus_one == 3);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("score", &msg)) {
        CHECK(msg.epoch == 2 && msg.has_frame_number && msg.frame_number == 0);
        CHECK(!msg.frame.mission_end.has_game_update);
        CHECK(msg.frame.mission_end.victory_points_plus_one == 101);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("not_flying", &msg)) {
        CHECK(msg.frame.has_flying && !msg.frame.flying);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("foreign_frame", &msg)) {
        CHECK(msg.frame.update_count == 1 && msg.frame.update[0].ship_id == 1);
        CHECK(msg.frame.event_count == 2);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("presence", &msg)) {
        CHECK(msg.has_presence && msg.presence.player == 1 && msg.presence.paused);
        CHECK(msg.presence.callsign != NULL && strcmp(msg.presence.callsign, "Maniac") == 0);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
    if (Find("foreign_presence", &msg)) {
        CHECK(!msg.has_frame && !msg.has_chat);
        CHECK(msg.has_presence && msg.presence.player == 1 && !msg.presence.has_paused);
        pb_release(wcnet_NetworkMessage_fields, &msg);
    }
}

#endif

static void CheckRefusals(void)
{
    /* game {} without its required assigned_player_id */
    static const unsigned char noPlayer[] = { 0x12, 0x02, 0x08, 0x01 };
    /* frame { update { loc { pos { x } } } }: y and z are required */
    static const unsigned char halfVector[] = {
        0x1a, 0x0b, 0x0a, 0x09, 0x12, 0x07, 0x0a, 0x05, 0x0d, 0x01, 0x00, 0x00, 0x00
    };
    wcnet_NetworkMessage msg;
    pb_istream_t in;

    in = pb_istream_from_buffer(noPlayer, sizeof(noPlayer));
    memset(&msg, 0, sizeof(msg));
    CHECK(!pb_decode(&in, wcnet_NetworkMessage_fields, &msg));
    pb_release(wcnet_NetworkMessage_fields, &msg);
    in = pb_istream_from_buffer(halfVector, sizeof(halfVector));
    memset(&msg, 0, sizeof(msg));
    CHECK(!pb_decode(&in, wcnet_NetworkMessage_fields, &msg));
    pb_release(wcnet_NetworkMessage_fields, &msg);
#ifdef NET_CODEC_WC2
    in = pb_istream_from_buffer(kSent_start_view, sizeof(kSent_start_view) - 3);
#else
    in = pb_istream_from_buffer(kSent_start_state, sizeof(kSent_start_state) - 3);
#endif
    memset(&msg, 0, sizeof(msg));
    CHECK(!pb_decode(&in, wcnet_NetworkMessage_fields, &msg));
    pb_release(wcnet_NetworkMessage_fields, &msg);
}

int main(void)
{
    CheckRoundTrips();
    CheckValues();
    CheckRefusals();
    if (nFailures != 0) {
        printf(NET_CODEC_NAME ": %d failures\n", nFailures);
        return 1;
    }
    printf(NET_CODEC_NAME ": %u messages OK\n", (unsigned)(sizeof(kVectors) / sizeof(kVectors[0])));
    return 0;
}
