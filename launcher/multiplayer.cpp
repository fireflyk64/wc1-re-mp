/* The launcher's Multiplayer tab: the room joined before the game and the
 * browser pages' public lobby (net/lobby.h), shown through the
 * Multiplayer global. */
#include "multiplayer.h"

#include "net/lobby.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace {

/* A text field's line, trimmed, as a fixed-size option; a longer one is cut
   where a character starts. */
void copy_text_option(std::string_view text, char *target, size_t capacity)
{
    const auto first = text.find_first_not_of(' ');
    text = first == std::string_view::npos
        ? std::string_view()
        : text.substr(first, text.find_last_not_of(' ') - first + 1);
    size_t size = std::min(text.size(), capacity - 1);
    while (size > 0 && size < text.size() && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80)
        size--;
    std::memcpy(target, text.data(), size);
    target[size] = '\0';
}

/* A room's text as the valid UTF-8 Slint requires: a name or line can be
   cut inside a character, and a peer can send anything. */
slint::SharedString room_text(std::string_view text)
{
    std::string valid;
    size_t at = 0;

    while (at < text.size()) {
        const auto lead = static_cast<unsigned char>(text[at]);
        const size_t length = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2
            : lead >= 0xe0 && lead < 0xf0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
        char32_t code = length == 1 ? lead : lead & (length == 2 ? 0x1f : length == 3 ? 0x0f : 0x07);
        size_t index = 1;
        while (index < length && at + index < text.size() &&
               (static_cast<unsigned char>(text[at + index]) & 0xc0) == 0x80)
            code = (code << 6) | (static_cast<unsigned char>(text[at + index++]) & 0x3f);
        const char32_t least = length == 3 ? 0x800 : length == 4 ? 0x10000 : 0;
        if (length == 0 || index < length || code < least || code > 0x10ffff ||
            (code >= 0xd800 && code < 0xe000)) {
            valid += '?';
            at += index;
            continue;
        }
        valid.append(text.substr(at, length));
        at += length;
    }
    return slint::SharedString(valid);
}

/* The Multiplayer tab's room (src/port/net/lobby.h). Joining waits for the
   lobby server, so it runs on a thread of its own; once in, the room is read
   ten times a second for its seats and chat. */
class RoomSession {
public:
    explicit RoomSession(const slint::ComponentHandle<LauncherWindow> &launcher)
        : window(launcher)
    {
        mp().set_room_available(SdlNetLobbyAvailable() != 0);
        mp().set_room_lines(lines);
        mp().on_room_join_requested([this]() { join(); });
        mp().on_room_leave_requested([this]() { leave(); });
        mp().on_room_chat([this](const slint::SharedString &text) {
            char said[256];
            copy_text_option(std::string_view(text), said, sizeof(said));
            if (mp().get_room_joined() && said[0] != '\0') {
                SdlNetLobbySay(said);
                tick();
            }
        });
        mp().on_room_mission_chosen([this]() {
            if (mp().get_room_joined() && SdlNetLobbyIsHost())
                SdlNetLobbySetMission(chosen_series(), chosen_mission());
        });
        mp().on_room_code_requested([this]() {
            char code[16];
            SdlNetLobbyNewCode(code, sizeof(code));
            mp().set_net_where(slint::SharedString(code));
        });
    }

    ~RoomSession()
    {
        if (joiner.joinable())
            joiner.join();
    }

    bool joining() const
    {
        return joiner.joinable();
    }

    /* The mission this launch flies, series 0 for the barracks: the host's
       choice, which its start tells the room, or the one a guest's host
       started. */
    void start(int &series, int &mission)
    {
        series = 0;
        mission = 0;
        if (!mp().get_room_joined())
            return;
        if (SdlNetLobbyIsHost()) {
            series = chosen_series();
            mission = series > 0 ? chosen_mission() : 0;
            SdlNetLobbySetMission(series, mission);
            SdlNetLobbyStart();
        } else if (!SdlNetLobbyStarted(&series, &mission) || series <= 0) {
            series = 0;
            mission = 0;
        }
    }

    // The game keeps the room it plays in; otherwise the launcher leaves it.
    void close(bool playing)
    {
        timer.stop();
        if (joiner.joinable())
            joiner.join();
        if (!playing)
            SdlNetLobbyLeave();
    }

private:
    void join()
    {
        char code[SDL_LAUNCHER_NET_WHERE_CAPACITY];
        char name[SDL_LAUNCHER_NET_CALLSIGN_CAPACITY];
        char password[SDL_LAUNCHER_NET_PASSWORD_CAPACITY];

        if (joiner.joinable() || mp().get_room_joined() || !SdlNetLobbyAvailable())
            return;
        copy_text_option(std::string_view(mp().get_net_where()), code, sizeof(code));
        copy_text_option(std::string_view(mp().get_net_callsign()), name, sizeof(name));
        copy_text_option(std::string_view(mp().get_net_password()), password, sizeof(password));
        if (code[0] == '\0')
            return;
        // The room hears whether the game has one, and a host whose game has
        // another turns this pilot away before anyone flies.
        SdlNetLobbySetPassword(password);
        // The field keeps the code joined, which WCROOM hands the game.
        mp().set_net_where(slint::SharedString(code));
        mp().set_room_error("");
        mp().set_room_joining(true);
        joiner = std::thread([this, alive = std::weak_ptr<int>(token), room = std::string(code),
                              pilot = std::string(name)]() {
            const bool ok = SdlNetLobbyJoin(room.c_str(), pilot.c_str()) != 0;
            const std::string error = ok ? std::string() : std::string(SdlNetLobbyError());
            slint::invoke_from_event_loop([this, alive, ok, error, room]() {
                if (!alive.expired())
                    joined(ok, error, room);
            });
        });
    }

    void joined(bool ok, const std::string &error, const std::string &room)
    {
        joiner.join();
        mp().set_room_joining(false);
        if (!ok) {
            mp().set_room_error(room_text(error));
            return;
        }
        lines->clear();
        shownSeats.clear();
        startHeard = false;
        mp().set_room_code(room_text(room));
        mp().set_room_joined(true);
        if (SdlNetLobbyIsHost())
            SdlNetLobbySetMission(chosen_series(), chosen_mission());
        tick();
        timer.start(slint::TimerMode::Repeated, std::chrono::milliseconds(100), [this]() { tick(); });
    }

    void leave()
    {
        char line[256];

        if (joiner.joinable())
            return;
        timer.stop();
        SdlNetLobbyLeave();
        // The room's last lines go with it.
        while (SdlNetLobbyTakeLine(line, sizeof(line))) {
        }
        lines->clear();
        shownSeats.clear();
        mp().set_room_seats(std::make_shared<slint::VectorModel<RoomSeat>>());
        mp().set_room_joined(false);
        mp().set_room_host(false);
    }

    void tick()
    {
        SdlNetLobbySeat seats[SDL_NET_LOBBY_SEATS];
        char line[256];
        int series = 0;
        int mission = 0;

        SdlNetLobbyPoll();
        // Turned away for the password: the room is left, and the tab says why.
        if (SdlNetLobbyTakeRefusal()) {
            const std::string why = SdlNetLobbyError();
            leave();
            mp().set_room_error(room_text(why));
            return;
        }
        const int count = SdlNetLobbySeats(seats, SDL_NET_LOBBY_SEATS);
        std::vector<RoomSeat> roster;
        for (int seat = 0; seat < count; ++seat) {
            RoomSeat shown;
            shown.present = seats[seat].present != 0;
            shown.name = room_text(std::string_view(seats[seat].name,
                                                    strnlen(seats[seat].name, sizeof(seats[seat].name))));
            shown.you = seats[seat].self != 0;
            shown.host = seat == 0 && shown.present;
            shown.flying = seats[seat].flying != 0;
            roster.push_back(shown);
        }
        if (roster != shownSeats) {
            shownSeats = roster;
            mp().set_room_seats(std::make_shared<slint::VectorModel<RoomSeat>>(std::move(roster)));
        }
        mp().set_room_host(SdlNetLobbyIsHost() != 0);
        while (SdlNetLobbyTakeLine(line, sizeof(line))) {
            lines->push_back(room_text(line));
            if (lines->row_count() > 200)
                lines->erase(0);
        }
        // A guest's game starts with the host's, as on dosbox3d's page.
        if (!startHeard && !SdlNetLobbyIsHost() && SdlNetLobbyStarted(&series, &mission)) {
            startHeard = true;
            window->invoke_launch_requested(SDL_LAUNCHER_CAMPAIGN_WC1, false);
        }
    }

    int chosen_series() const
    {
        return mp().get_room_pick_mission() ? std::max(1, mp().get_room_series()) : 0;
    }

    int chosen_mission() const
    {
        return std::max(0, mp().get_room_mission());
    }

    const Multiplayer &mp() const { return window->global<Multiplayer>(); }

    slint::ComponentHandle<LauncherWindow> window;
    slint::Timer timer;
    std::thread joiner;
    // Gone with the session, so a join answered after it is ignored.
    std::shared_ptr<int> token = std::make_shared<int>(0);
    std::shared_ptr<slint::VectorModel<slint::SharedString>> lines =
        std::make_shared<slint::VectorModel<slint::SharedString>>();
    std::vector<RoomSeat> shownSeats;
    bool startHeard = false;
};

/* The Multiplayer tab's public lobby (src/port/net/lobby.h). Entering waits
   for the lobby server, so it runs on a thread of its own; once in, the lobby
   is read ten times a second, and it offers the room joined to those who look
   for an open game. */
class HallSession {
public:
    explicit HallSession(const slint::ComponentHandle<LauncherWindow> &launcher)
        : window(launcher)
    {
        mp().set_hall_lines(lines);
        mp().on_hall_enter_requested([this]() { enter(); });
        mp().on_hall_leave_requested([this]() { leave(); });
        mp().on_hall_chat([this](const slint::SharedString &text) {
            char said[256];
            copy_text_option(std::string_view(text), said, sizeof(said));
            if (!mp().get_hall_in() || said[0] == '\0')
                return false;
            const int answer = SdlNetHallSay(said);
            notify(answer);
            tick();
            return answer == SDL_NET_HALL_SENT;
        });
        mp().on_hall_advertise_requested([this]() {
            if (!mp().get_hall_in() || !mp().get_room_joined())
                return;
            notify(SdlNetHallAdvertise());
            tick();
        });
        mp().on_hall_open_game_requested([this]() { look(); });
    }

    ~HallSession()
    {
        if (enterer.joinable())
            enterer.join();
    }

    // A game in a room keeps the lobby, which keeps offering the room;
    // otherwise the launcher leaves it.
    void close(bool playing)
    {
        timer.stop();
        if (enterer.joinable())
            enterer.join();
        if (!playing)
            SdlNetHallLeave();
    }

private:
    void enter()
    {
        char name[SDL_LAUNCHER_NET_CALLSIGN_CAPACITY];

        if (enterer.joinable() || mp().get_hall_in() || !SdlNetLobbyAvailable())
            return;
        copy_text_option(std::string_view(mp().get_net_callsign()), name, sizeof(name));
        mp().set_hall_error("");
        mp().set_hall_notice(HallNotice::None);
        mp().set_hall_entering(true);
        enterer = std::thread([this, alive = std::weak_ptr<int>(token), pilot = std::string(name)]() {
            const bool ok = SdlNetHallEnter(pilot.c_str()) != 0;
            const std::string error = ok ? std::string() : std::string(SdlNetHallError());
            slint::invoke_from_event_loop([this, alive, ok, error]() {
                if (!alive.expired())
                    entered(ok, error);
            });
        });
    }

    void entered(bool ok, const std::string &error)
    {
        enterer.join();
        mp().set_hall_entering(false);
        if (!ok) {
            mp().set_hall_error(room_text(error));
            return;
        }
        lines->clear();
        mp().set_hall_in(true);
        tick();
        timer.start(slint::TimerMode::Repeated, std::chrono::milliseconds(100), [this]() { tick(); });
    }

    void leave()
    {
        if (enterer.joinable())
            return;
        timer.stop();
        SdlNetHallLeave();
        lines->clear();
        looking = false;
        mp().set_hall_in(false);
        mp().set_hall_pilots(0);
        mp().set_hall_notice(HallNotice::None);
    }

    // "Join open game": the first open room answered is joined as Join room does.
    void look()
    {
        if (!mp().get_hall_in() || mp().get_room_busy() || looking)
            return;
        SdlNetHallAskRooms();
        looking = true;
        lookUntil = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        mp().set_hall_notice(HallNotice::Looking);
    }

    void tick()
    {
        char line[256];
        char code[SDL_LAUNCHER_NET_WHERE_CAPACITY];
        int freeSeats = 0;
        const auto now = std::chrono::steady_clock::now();

        // A join in progress still writes the room's seats on its thread.
        if (!mp().get_room_joining())
            SdlNetHallPoll();
        mp().set_hall_pilots(SdlNetHallPilots());
        while (SdlNetHallTakeLine(line, sizeof(line))) {
            lines->push_back(room_text(line));
            if (lines->row_count() > 200)
                lines->erase(0);
        }
        if (looking) {
            const int found = SdlNetHallTakeRoom(code, sizeof(code), &freeSeats);
            if (found == 1 && !mp().get_room_busy()) {
                looking = false;
                mp().set_hall_notice(HallNotice::None);
                mp().set_net_mode(SDL_LAUNCHER_NET_ROOM);
                mp().set_net_where(room_text(code));
                mp().invoke_room_join_requested();
            } else if (found == 1 || found < 0 || now >= lookUntil) {
                looking = false;
                mp().set_hall_notice(found == 1 ? HallNotice::None : HallNotice::NoOpenGame);
                noticeUntil = now + std::chrono::seconds(5);
            }
        } else if (mp().get_hall_notice() != HallNotice::None && now >= noticeUntil) {
            mp().set_hall_notice(HallNotice::None);
        }
    }

    // A line's or an advertisement's answer, shown a few seconds.
    void notify(int answer)
    {
        if (looking)
            return;
        mp().set_hall_notice(answer == SDL_NET_HALL_WAIT ? HallNotice::Wait
            : answer == SDL_NET_HALL_RULES ? HallNotice::Rules
            : answer == SDL_NET_HALL_NO_ROOM ? HallNotice::NoFreeSeat : HallNotice::None);
        noticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    }

    const Multiplayer &mp() const { return window->global<Multiplayer>(); }

    slint::ComponentHandle<LauncherWindow> window;
    slint::Timer timer;
    std::thread enterer;
    // Gone with the session, so an entry answered after it is ignored.
    std::shared_ptr<int> token = std::make_shared<int>(0);
    std::shared_ptr<slint::VectorModel<slint::SharedString>> lines =
        std::make_shared<slint::VectorModel<slint::SharedString>>();
    bool looking = false;
    std::chrono::steady_clock::time_point lookUntil;
    std::chrono::steady_clock::time_point noticeUntil;
};

} // namespace

struct LauncherMultiplayer::Sessions {
    explicit Sessions(const slint::ComponentHandle<LauncherWindow> &window)
        : room(window), hall(window)
    {
    }

    RoomSession room;
    HallSession hall;
};

LauncherMultiplayer::LauncherMultiplayer(const slint::ComponentHandle<LauncherWindow> &launcher)
    : window(launcher), sessions(std::make_unique<Sessions>(launcher))
{
}

LauncherMultiplayer::~LauncherMultiplayer() = default;

void LauncherMultiplayer::load(const SdlLauncherOptions &options) const
{
    const auto &mp = window->global<Multiplayer>();
    mp.set_net_mode(std::clamp(options.netMode, static_cast<int>(SDL_LAUNCHER_NET_ALONE),
                               static_cast<int>(SDL_LAUNCHER_NET_JOIN)));
    mp.set_net_where(slint::SharedString(options.netWhere));
    mp.set_net_callsign(slint::SharedString(options.netCallsign));
    mp.set_net_password(slint::SharedString(options.netPassword));
}

void LauncherMultiplayer::save(SdlLauncherOptions &options) const
{
    const auto &mp = window->global<Multiplayer>();
    options.netMode = std::clamp(mp.get_net_mode(), static_cast<int>(SDL_LAUNCHER_NET_ALONE),
                                 static_cast<int>(SDL_LAUNCHER_NET_JOIN));
    copy_text_option(std::string_view(mp.get_net_where()), options.netWhere,
                     sizeof(options.netWhere));
    copy_text_option(std::string_view(mp.get_net_callsign()), options.netCallsign,
                     sizeof(options.netCallsign));
    copy_text_option(std::string_view(mp.get_net_password()), options.netPassword,
                     sizeof(options.netPassword));
}

bool LauncherMultiplayer::ready() const
{
    return window->global<Multiplayer>().get_net_ready();
}

bool LauncherMultiplayer::joining() const
{
    return sessions->room.joining();
}

void LauncherMultiplayer::start(int &series, int &mission)
{
    sessions->room.start(series, mission);
}

void LauncherMultiplayer::close(bool accepted)
{
    sessions->room.close(accepted);
    // A game alone reads no lobby: its seat there goes back.
    sessions->hall.close(accepted && SdlNetLobbyJoined());
}
