/* Chat in flight, as dosbox3d's: 0 opens a line at the foot of the view,
 * Enter sends it and Escape drops it. /rocks, /bumps and /latency change
 * the shared game's settings, on the host; /chase lets a drone fly free of
 * the leader, and back. A drone riding along is the leader's copilot: its
 * keys move the leader's energy and set its speed. */
#include "game.h"
#include "net/net.h"
#include "wc2/wc2_internal.h"

#include <string.h>

#include <SDL.h>

#define NET_CHAT_LENGTH 70

static int bNetChatOpen;
static int bNetChatSkipText;
static SDL_bool bNetChatTextWasActive;
static char szNetChatLine[NET_CHAT_LENGTH + 1];
static char szNetChatShown[NET_CHAT_LENGTH + 8];

static void NetChatShow(void)
{
    SDL_snprintf(szNetChatShown, sizeof(szNetChatShown), "> %s_", szNetChatLine);
    SetHudMessageText(szNetChatShown, g_cYellowColour, 600);
}

static void NetChatClose(void)
{
    bNetChatOpen = 0;
    szNetChatLine[0] = '\0';
    if (!bNetChatTextWasActive)
        SDL_StopTextInput();
    SetHudMessageText(szNetChatShown, g_cYellowColour, 1);
}

void SdlNetNotice(const char *text)
{
    static char notice[96];

    SDL_strlcpy(notice, text, sizeof(notice));
    SdlNetLog(1, "%s", notice);
    if (SdlNetInFlight())
        SetHudMessageText(notice, g_cYellowColour, 100);
}

static int NetChatWord(const char *line, const char *command, const char **argument)
{
    size_t length = strlen(command);

    if (SDL_strncasecmp(line, command, length) != 0 || (line[length] != ' ' && line[length] != '\0'))
        return 0;
    *argument = line + length;
    while (**argument == ' ')
        (*argument)++;
    return 1;
}

static void NetChatCommand(const char *line)
{
    const char *argument;

    if (NetChatWord(line, "/chase", &argument)) {
        if (SdlNetRole() == NET_ROLE_CLIENT && SdlNetSeat() == 1)
            SdlNetToggleChase();
        else
            SdlNetNotice("Only a drone flies free");
        return;
    }
    if (SdlNetRole() != NET_ROLE_SERVER) {
        SdlNetNotice("Only the host changes that");
        return;
    }
    if (NetChatWord(line, "/rocks", &argument)) {
        if (SDL_strcasecmp(argument, "off") == 0)
            SdlNetSetRocks(NET_ROCKS_OFF);
        else if (SDL_strcasecmp(argument, "soft") == 0)
            SdlNetSetRocks(NET_ROCKS_SOFT);
        else if (SDL_strcasecmp(argument, "on") == 0)
            SdlNetSetRocks(NET_ROCKS_ON);
        else
            SdlNetNotice("/rocks on, soft or off");
    } else if (NetChatWord(line, "/bumps", &argument)) {
        if (SDL_strcasecmp(argument, "harmless") == 0)
            SdlNetSetWingBumps(1);
        else if (SDL_strcasecmp(argument, "game") == 0)
            SdlNetSetWingBumps(0);
        else
            SdlNetNotice("/bumps harmless or game");
    } else if (NetChatWord(line, "/latency", &argument)) {
        if (SDL_strcasecmp(argument, "low") == 0)
            SdlNetSetMode(NET_MODE_LOW);
        else if (SDL_strcasecmp(argument, "high") == 0)
            SdlNetSetMode(NET_MODE_HIGH);
        else if (SDL_strcasecmp(argument, "auto") == 0)
            SdlNetSetMode(0);
        else
            SdlNetNotice("/latency auto, low or high");
    } else {
        SdlNetNotice("/rocks, /bumps or /latency");
    }
}

/* A drone's keys, riding along (dosbox3d's copilot): Up and Down move the
 * shields to the rear and the front, the fire key the shields into the
 * guns, Return the guns into the weaker shield, + and - the cruising
 * speed. They go to the host, not to this game. */
int SdlNetCopilotKey(const SDL_Event *event)
{
    wcnet_Event *copilot;
    int action;

    if ((event->type != SDL_KEYDOWN && event->type != SDL_KEYUP) || !SdlNetChasing() ||
        !SdlNetInFlight())
        return 0;
    switch (event->key.keysym.sym) {
    case SDLK_UP:
        action = wcnet_Copilot_Action_SHIELDS_TO_REAR;
        break;
    case SDLK_DOWN:
        action = wcnet_Copilot_Action_SHIELDS_TO_FRONT;
        break;
    case SDLK_SPACE:
        action = wcnet_Copilot_Action_SHIELDS_TO_GUNS;
        break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        action = wcnet_Copilot_Action_GUNS_TO_WEAKEST;
        break;
    case SDLK_EQUALS:
    case SDLK_PLUS:
    case SDLK_KP_PLUS:
        action = wcnet_Copilot_Action_SPEED_UP;
        break;
    case SDLK_MINUS:
    case SDLK_KP_MINUS:
        action = wcnet_Copilot_Action_SPEED_DOWN;
        break;
    default:
        return 0;
    }
    if (event->type == SDL_KEYUP || event->key.repeat)
        return 1;
    copilot = SdlNetQueueEvent(NULL, NULL);
    if (copilot != NULL) {
        copilot->has_copilot = true;
        copilot->copilot.has_action = true;
        copilot->copilot.action = (wcnet_Copilot_Action)action;
    }
    return 1;
}

/* Takes the events the chat line is typing; 1 when the game is not to see one. */
int SdlNetChatEvent(const SDL_Event *event)
{
    size_t length;

    if (!bNetChatOpen) {
        if (event->type == SDL_KEYDOWN && event->key.keysym.sym == SDLK_0 &&
            !event->key.repeat && SdlNetInFlight() && SdlNetSessionRunning()) {
            bNetChatOpen = 1;
            bNetChatSkipText = 1;
            szNetChatLine[0] = '\0';
            /* The port reads keys, not text, until a line is typed. */
            bNetChatTextWasActive = SDL_IsTextInputActive();
            if (!bNetChatTextWasActive)
                SDL_StartTextInput();
            NetChatShow();
            return 1;
        }
        return SdlNetCopilotKey(event);
    }
    if (!SdlNetInFlight()) {
        NetChatClose();
        return 0;
    }
    switch (event->type) {
    case SDL_TEXTINPUT:
        if (bNetChatSkipText) {
            bNetChatSkipText = 0;
            if (strcmp(event->text.text, "0") == 0)
                return 1;
        }
        length = strlen(szNetChatLine);
        SDL_strlcpy(szNetChatLine + length, event->text.text, sizeof(szNetChatLine) - length);
        NetChatShow();
        return 1;
    case SDL_KEYDOWN:
        bNetChatSkipText = 0;
        switch (event->key.keysym.sym) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (szNetChatLine[0] == '/')
                NetChatCommand(szNetChatLine);
            else if (szNetChatLine[0] != '\0')
                SdlNetSendChat(szNetChatLine);
            NetChatClose();
            break;
        case SDLK_ESCAPE:
            NetChatClose();
            break;
        case SDLK_BACKSPACE:
            length = strlen(szNetChatLine);
            if (length > 0)
                szNetChatLine[length - 1] = '\0';
            NetChatShow();
            break;
        default:
            break;
        }
        return 1;
    default:
        /* Key releases reach the game, so none of its keys stays held. */
        return 0;
    }
}
