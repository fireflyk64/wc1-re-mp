/* libFuzzer target for what another player's game sends: a message, decoded
 * as the transport decodes one, handled as the session handles it in flight,
 * and the flight goes on. It is hosted by wc1-re's flight harness
 * (fuzz/wc1Flight.c), which flies the mission; wc1-re's Makefile builds it
 * (make check-fuzz-net) with AddressSanitizer and UndefinedBehaviorSanitizer.
 *
 * Input: one byte (bit 0: the message is a guest's and this machine hosts;
 * otherwise it is the host's and this machine is a wingman), then messages,
 * each a 16-bit little-endian length and a NetworkMessage of that length.
 * tests/net_fuzz.py writes the seeds and runs it.
 *
 * Environment: WC1_FLIGHT_DATA is a disposable copy of the game directory. */
#include "flight.h"

#include "net/net_internal.h"

#include <pb_decode.h>

#include <unistd.h>

/* Ticks flown before the messages, after each, and alone after the session,
 * as a wingman whose host has gone flies on. */
#define TICKS_BEFORE 5
#define TICKS_AFTER 4
#define TICKS_ALONE 40
#define MESSAGE_LIMIT 16

void SdlNetTestBegin(int fromClient);
void SdlNetTestMessage(wcnet_NetworkMessage *msg);
void SdlNetTestEnd(void);

/* wc1Flight.c's actions, which this target never applies. */
static int exitExpected = 1;

void Require(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s (%s)\n", message, SDL_GetError());
        abort();
    }
}

static void CheckExit(void)
{
    /* The game's fatal errors call exit(0); make libFuzzer keep the input. */
    Require(exitExpected, "the game exited on a message");
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    const char *directory = getenv("WC1_FLIGHT_DATA");
    unsigned char counts[14];

    (void)argc;
    (void)argv;
    Require(directory != NULL && chdir(directory) == 0,
            "set WC1_FLIGHT_DATA to a copy of the game data; tests/net_fuzz.py does");
    Require(atexit(CheckExit) == 0, "register the exit check");
    StartFlightGame();
    Require(LoadFlightCampaign(0, counts) && counts[1] > 0, "Wing Commander's first mission");
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    size_t at = 1;
    int messages = 0;
    int tick;

    if (size < 3)
        return -1;
    exitExpected = 0;
    BeginFlight(0, 1, 0);
    for (tick = 0; tick < TICKS_BEFORE && FlightContinues(); tick++)
        FlightStep(-1);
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
        if (pb_decode(&in, wcnet_NetworkMessage_fields, &msg))
            SdlNetTestMessage(&msg);
        SdlNetFreeMessage(&msg);
        for (tick = 0; tick < TICKS_AFTER && FlightContinues(); tick++)
            FlightStep(-1);
    }
    SdlNetTestEnd();
    for (tick = 0; tick < TICKS_ALONE && FlightContinues(); tick++)
        FlightStep(-1);
    EndFlight();
    exitExpected = 1;
    return 0;
}
