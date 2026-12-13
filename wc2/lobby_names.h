/* Wing Commander II's names on the pages (net/lobby.h): its room codes'
 * tag and its id in a room are the campaign's, "WC2-4821" and "wc2", or
 * Special Operations' ("SO1", "wc2so1"). */
#ifndef WC2_MP_LOBBY_NAMES_H
#define WC2_MP_LOBBY_NAMES_H

const char *SdlNetLobbyTag(void);
const char *SdlNetLobbyGameId(void);

#define NET_LOBBY_TAG SdlNetLobbyTag()
#define NET_LOBBY_TAG_FORMAT "%s"
#define NET_LOBBY_TAG_ARGUMENT SdlNetLobbyTag(),
#define NET_LOBBY_ID SdlNetLobbyGameId()
#define NET_LOBBY_ID_FORMAT "%s"
#define NET_LOBBY_ID_ARGUMENT SdlNetLobbyGameId(),

#endif /* WC2_MP_LOBBY_NAMES_H */
