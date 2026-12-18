/* Wing Commander II's names on the pages (net/lobby.h): its room codes'
 * tag and its id in a room are the campaign's, "WC2-4821" and "wc2", or
 * Special Operations' ("SO1", "wc2so1"); and the launcher's room guest
 * launches the room's campaign. */
#ifndef WC2_MP_LOBBY_NAMES_H
#define WC2_MP_LOBBY_NAMES_H

const char *SdlNetLobbyTag(void);
const char *SdlNetLobbyGameId(void);
/* The campaign a launch plays (0 WC2, 1 SO1, 2 SO2), as the launcher
 * chose it, for the names above before the game selects it. */
void SdlNetLobbySetCampaign(int campaign);
/* The campaign a guest launches in a room: the one its host's start names,
 * else the one its code's tag does. 0 WC2, 1 SO1, 2 SO2. */
int SdlNetRoomCampaign(const char *code);

#define NET_LOBBY_TAG SdlNetLobbyTag()
#define NET_LOBBY_TAG_FORMAT "%s"
#define NET_LOBBY_TAG_ARGUMENT SdlNetLobbyTag(),
#define NET_LOBBY_ID SdlNetLobbyGameId()
#define NET_LOBBY_ID_FORMAT "%s"
#define NET_LOBBY_ID_ARGUMENT SdlNetLobbyGameId(),

/* In the launcher's Multiplayer tab (launcher/multiplayer.h): a guest
 * launches the campaign of the room it joined. */
#define MP_GUEST_LAUNCH SdlNetRoomCampaign(std::string(mp().get_room_code()).c_str())

#endif /* WC2_MP_LOBBY_NAMES_H */
