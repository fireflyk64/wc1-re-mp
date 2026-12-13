/* The launcher's Multiplayer tab (multiplayer.slint) for wc1-re's Slint
 * launcher: the co-op settings, the room joined before the game, and the
 * browser pages' public lobby (net/lobby.h). */
#ifndef SDL_PORT_LAUNCHER_MULTIPLAYER_H
#define SDL_PORT_LAUNCHER_MULTIPLAYER_H

#include "launcher.h"
#include "launcher_api.h"

#include <memory>

/* What a room's guest launches when its host starts: WC1's campaign. A port
 * of another game defines its own (wc2/lobby_names.h: the room's). */
#ifndef MP_GUEST_LAUNCH
#define MP_GUEST_LAUNCH SDL_LAUNCHER_CAMPAIGN_WC1, false
#endif

class LauncherMultiplayer {
public:
    explicit LauncherMultiplayer(const slint::ComponentHandle<LauncherWindow> &window);
    ~LauncherMultiplayer();

    /* The co-op settings into the tab, and back into the options. */
    void load(const SdlLauncherOptions &options) const;
    void save(SdlLauncherOptions &options) const;
    /* A room or a host to join has its code or address. */
    bool ready() const;
    /* The room is being joined: a launch waits for the lobby's answer. */
    bool joining() const;
    /* The mission this launch flies in the room joined here (series 0 for
     * the barracks): the host's, which it tells the room, or the one a
     * guest's host started. */
    void start(int &series, int &mission);
    /* The launcher closes, ACCEPTED when a game starts. */
    void close(bool accepted);

private:
    struct Sessions;
    slint::ComponentHandle<LauncherWindow> window;
    std::unique_ptr<Sessions> sessions;
};

#endif
