/* The launcher's and the command line's co-op choices, as the variables
 * the session reads (WCROOM, WCHOST, WCPORT, WCNET, WCCALLSIGN). */
#include "net/launch.h"

#include "launcher/launcher_api.h"
#include "platform/options.h"

#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A room code, address or callsign from the command line: printable ASCII,
 * which the launcher's text fields can show. */
static int SdlCopyNetArgument(const char *text, char *target, size_t capacity)
{
    const char *character;

    if (text[0] == '\0')
        return 0;
    for (character = text; *character != '\0'; character++) {
        if (*character < ' ' || *character > '~')
            return 0;
    }
    return SDL_strlcpy(target, text, capacity) < capacity;
}

/* Splits "host", "host:port" or "[IPv6 address]:port" into the values of
 * WCHOST and WCPORT; port is empty when the address names none. */
static int SdlSplitNetAddress(const char *address, char *host, size_t hostSize,
                              char *port, size_t portSize)
{
    const char *hostEnd;
    const char *colon;
    char *end;
    long number;

    if (address[0] == '[') {
        address++;
        hostEnd = strchr(address, ']');
        if (hostEnd == NULL || (hostEnd[1] != '\0' && hostEnd[1] != ':'))
            return 0;
        colon = hostEnd[1] == ':' ? hostEnd + 1 : NULL;
    } else {
        colon = strchr(address, ':');
        /* A bare IPv6 address names no port. */
        if (colon != NULL && strchr(colon + 1, ':') != NULL)
            colon = NULL;
        hostEnd = colon != NULL ? colon : address + strlen(address);
    }
    if (hostEnd == address || (size_t)(hostEnd - address) >= hostSize)
        return 0;
    memcpy(host, address, hostEnd - address);
    host[hostEnd - address] = '\0';
    port[0] = '\0';
    if (colon == NULL)
        return 1;
    number = strtol(colon + 1, &end, 10);
    if (colon[1] < '0' || colon[1] > '9' || *end != '\0' || number < 1 || number > 65535)
        return 0;
    return SDL_snprintf(port, portSize, "%ld", number) < (int)portSize;
}

/* src/port/net/ reads its settings with getenv. */
static int SdlSetNetVariable(const char *name, const char *value)
{
#ifdef _WIN32
    /* There SDL_setenv changes only the Win32 environment, which getenv
     * does not read. */
    return _putenv_s(name, value) == 0;
#else
    return SDL_setenv(name, value, 1) == 0;
#endif
}

static int SdlNetVariableSet(const char *name)
{
    const char *value = getenv(name);

    return value != NULL && value[0] != '\0';
}

/* Sets the variables that choose a co-op game and clears the other ways to
 * play; WCNET=0 plays alone whatever WCPORT says. */
static int SdlSetNetGame(int mode, const char *where)
{
    char host[SDL_LAUNCHER_NET_WHERE_CAPACITY];
    char port[8];

    host[0] = '\0';
    port[0] = '\0';
    if ((mode == SDL_LAUNCHER_NET_ROOM && where[0] == '\0') ||
        (mode == SDL_LAUNCHER_NET_JOIN &&
         !SdlSplitNetAddress(where, host, sizeof(host), port, sizeof(port))))
        return 0;
    return SdlSetNetVariable("WCROOM", mode == SDL_LAUNCHER_NET_ROOM ? where : "") &&
           SdlSetNetVariable("WCHOST", host) &&
           SdlSetNetVariable("WCNET", mode == SDL_LAUNCHER_NET_HOST ? "1"
                                      : mode == SDL_LAUNCHER_NET_ALONE ? "0" : "") &&
           (port[0] == '\0' || SdlSetNetVariable("WCPORT", port));
}

/* The co-op game chosen on the command line, as the launcher left it,
 * overrides the environment's; one saved in the launcher gives way to it. */
int SdlNetApplyLauncherOptions(const SdlLauncherOptions *options)
{
    int chosen;

    chosen = SdlOptionGiven(options, SDL_OPTION_FIELD(netMode)) ||
        (options->netMode != SDL_LAUNCHER_NET_ALONE && !SdlNetVariableSet("WCROOM") &&
         !SdlNetVariableSet("WCHOST") && !SdlNetVariableSet("WCNET") &&
         !SdlNetVariableSet("WCPORT"));
    if (chosen && !SdlSetNetGame(options->netMode, options->netWhere)) {
        fprintf(stderr, "Invalid %s: %s\n",
                options->netMode == SDL_LAUNCHER_NET_JOIN ? "host address" : "room code",
                options->netWhere);
        return 0;
    }
    /* The network flies a room's mission directly, as dosbox3d's page has it. */
    if (options->netSeries > 0) {
        char series[12];
        char mission[12];

        SDL_snprintf(series, sizeof(series), "%d", options->netSeries);
        SDL_snprintf(mission, sizeof(mission), "%d", options->netMission);
        if (!SdlSetNetVariable("SERIES", series) || !SdlSetNetVariable("MIS", mission))
            return 0;
    }
    /* A password is one launch's, never saved: given here, it is the game's. */
    if (options->netPassword[0] != '\0' && !SdlSetNetVariable("WCPASSWORD", options->netPassword))
        return 0;
    if (SdlOptionGiven(options, SDL_OPTION_FIELD(netCallsign)) ||
        (options->netMode != SDL_LAUNCHER_NET_ALONE && options->netCallsign[0] != '\0' &&
         !SdlNetVariableSet("WCCALLSIGN")))
        return SdlSetNetVariable("WCCALLSIGN", options->netCallsign);
    return 1;
}

int SdlNetLauncherArgument(const char *argument, SdlLauncherOptions *options)
{
    if (strncmp(argument, "--room=", 7) == 0) {
        if (!SdlCopyNetArgument(argument + 7, options->netWhere, sizeof(options->netWhere))) {
            fprintf(stderr, "Invalid room code: %s\n", argument + 7);
            return -1;
        }
        options->netMode = SDL_LAUNCHER_NET_ROOM;
        SdlMarkOptionGiven(options, SDL_OPTION_FIELD(netMode));
        SdlMarkOptionGiven(options, SDL_OPTION_FIELD(netWhere));
    } else if (strncmp(argument, "--join=", 7) == 0) {
        char host[SDL_LAUNCHER_NET_WHERE_CAPACITY];
        char port[8];

        if (!SdlCopyNetArgument(argument + 7, options->netWhere, sizeof(options->netWhere)) ||
            !SdlSplitNetAddress(options->netWhere, host, sizeof(host), port, sizeof(port))) {
            fprintf(stderr, "Invalid host address: %s (use host or host:port)\n",
                    argument + 7);
            return -1;
        }
        options->netMode = SDL_LAUNCHER_NET_JOIN;
        SdlMarkOptionGiven(options, SDL_OPTION_FIELD(netMode));
        SdlMarkOptionGiven(options, SDL_OPTION_FIELD(netWhere));
    } else if (strcmp(argument, "--host-game") == 0) {
        options->netMode = SDL_LAUNCHER_NET_HOST;
        SdlMarkOptionGiven(options, SDL_OPTION_FIELD(netMode));
    } else if (strncmp(argument, "--password=", 11) == 0) {
        if (!SdlCopyNetArgument(argument + 11, options->netPassword,
                                sizeof(options->netPassword))) {
            fprintf(stderr, "Invalid password (up to %d printable characters)\n",
                    SDL_LAUNCHER_NET_PASSWORD_CAPACITY - 1);
            return -1;
        }
    } else if (strcmp(argument, "--pause-forever") == 0) {
        /* Players who trust each other: a host waits for a paused guest as
         * long as its game runs, not five minutes. One launch's choice. */
        if (!SdlSetNetVariable("WCNET_PAUSE", "forever"))
            return -1;
    } else if (strncmp(argument, "--callsign=", 11) == 0) {
        if (!SdlCopyNetArgument(argument + 11, options->netCallsign,
                                sizeof(options->netCallsign))) {
            fprintf(stderr, "Invalid callsign: %s (up to 13 characters)\n", argument + 11);
            return -1;
        }
        SdlMarkOptionGiven(options, SDL_OPTION_FIELD(netCallsign));
    } else {
        return 0;
    }
    return 1;
}
