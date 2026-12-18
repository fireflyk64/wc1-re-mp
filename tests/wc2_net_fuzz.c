/* libFuzzer target for what another player's Wing Commander II sends, as
 * tests/net_fuzz.c is WC1's: a message, decoded as the transport decodes
 * one, handled as the session (wc2/) handles it in flight, and the flight
 * goes on. It is hosted by wc2-re's flight fuzzer (fuzz/flight.c), included
 * below for its game, its clock and its flight; wc2-re's Makefile builds it
 * (make check-fuzz-net) with AddressSanitizer and UndefinedBehaviorSanitizer.
 *
 * A host's briefing is handled where a wingman meets it, in the barracks
 * with the campaign record loaded; then the record goes to the engine as the
 * campaign loop gives it after the mission, which stops the game (exit) on
 * one it cannot run on. A briefing the session refuses must leave the game
 * as it was.
 *
 * Input: one byte (bit 0: the message is a guest's and this machine hosts;
 * otherwise it is the host's and this machine is a wingman), then messages,
 * each a 16-bit little-endian length and a NetworkMessage of that length.
 * tests/net_fuzz.py --game wc2 writes the seeds and runs it.
 *
 * Environment: WC2_TEST_ROOT is a disposable copy of the game directory. */
#define LLVMFuzzerInitialize FlightFuzzerInitialize
#define LLVMFuzzerTestOneInput FlightFuzzerTestOneInput
#include "flight.c"
#undef LLVMFuzzerInitialize
#undef LLVMFuzzerTestOneInput

#include "net/net_internal.h"

#include <pb_decode.h>

/* Ticks flown before the messages, after each, and alone after the session,
 * as a wingman whose host has gone flies on. */
#define TICKS_BEFORE 5
#define TICKS_AFTER 4
#define TICKS_ALONE 40
#define MESSAGE_LIMIT 16

void SdlNetTestBegin(int fromClient);
void SdlNetTestMessage(wcnet_NetworkMessage *msg);
void SdlNetTestEnd(void);

static void FlyTicks(int ticks)
{
    int tick;

    for (tick = 0; tick < ticks && !g_nArcadeState; tick++)
        FlightStep();
}

/* The host's briefing as a wingman takes it before its own: the record
 * loaded, as the barracks has it, and given to the engine after. It is not
 * saved, so each briefing meets the record the flight began with. */
static void TakeBriefing(wcnet_NetworkMessage *msg)
{
    int arcadeState = g_nArcadeState;

    Require(g_pCampaignGlobals == NULL, "no campaign record loaded in flight");
    LoadTemporaryCampaignGlobals();
    Require(g_pCampaignGlobals != NULL, "the flight's campaign record");
    SdlNetTestMessage(msg);
    InitializeCampaignConstellationState(g_pCampaignGlobals, 0);
    ReleasePacketSlot((void **)&g_pCampaignGlobals);
    g_nArcadeState = arcadeState;
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    /* Wing Commander II's first mission is the only flight; tests/net_fuzz.py
     * leaves out the flight fuzzer's seeds and inventory. */
    Require(SDL_setenv("WC2_FLIGHT_CAMPAIGN", "0", 1) == 0 &&
                SDL_setenv("WC2_FLIGHT_CASE", "0:1:0", 1) == 0,
            "choose the first mission");
    Require(getenv("WC2_FLIGHT_SEEDS") == NULL && getenv("WC2_FLIGHT_LIST") == NULL,
            "no flight seeds or inventory");
    return FlightFuzzerInitialize(argc, argv);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    size_t at = 1;
    int messages = 0;

    if (size < 3)
        return -1;
    inputActive = 1;
    ResetFlightInput(0);
    BeginFlight(1, 0, -1, 0);
    FlyTicks(TICKS_BEFORE);
    SdlNetTestBegin(data[0] & 1);
    while (size - at >= 2 && messages++ < MESSAGE_LIMIT) {
        size_t length = data[at] | ((size_t)data[at + 1] << 8);
        wcnet_NetworkMessage msg = wcnet_NetworkMessage_init_zero;
        pb_istream_t in;

        at += 2;
        if (length > size - at)
            length = size - at;
        in = pb_istream_from_buffer(data + at, length);
        at += length;
        if (pb_decode(&in, wcnet_NetworkMessage_fields, &msg)) {
            if (msg.has_briefing_start && !(data[0] & 1))
                TakeBriefing(&msg);
            else
                SdlNetTestMessage(&msg);
        }
        SdlNetFreeMessage(&msg);
        FlyTicks(TICKS_AFTER);
    }
    SdlNetTestEnd();
    FlyTicks(TICKS_ALONE);
    EndFlight();
    inputActive = 0;
    return 0;
}
