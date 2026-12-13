// What this site offers besides the games every copy of the page has.
//
// EXTRA_GAMES: the optional games of the registry (web/gamefiles.js: an entry with `optional: true`) this site turns
// on.  A game not named here does not exist for the page: it is in no menu and no list, its files are not known when
// dropped, its room codes are plain words in the lobby.  The optional games:
//
//   "doom"   DOOM played together, up to four (docs/doom.md)
//   "wolf"   Wolfenstein 3-D played together, up to four (docs/wolf3d.md)
//
// To have them on a site of your own (docs/optional-games.md):
//
//   export const EXTRA_GAMES = ["doom", "wolf"];
//
// and, for the page to offer their shareware under "Free: fetched when picked", `scripts/fetch-shareware.sh` (it puts
// the publishers' archives, checked, into web/demos; the build copies them).  Without the archives the games still
// play from a player's own files.
export const EXTRA_GAMES = [];

// DEFAULT_GAME: the game a plain visit starts with (a registry id: "doom"), as a link's ?game= would name it; fetched
// then if it is one of the free ones.  Empty: the page's own start (Wing Commander where this browser holds it, else
// the built-in RetroVega).
export const DEFAULT_GAME = "";

// LOBBY: the name of this site's public lobby on the lobby server ("DOOM-LOBBY"), where its visitors meet and its
// rooms are offered.  Empty: the lobby every site shares, WC-LOBBY.  A link's ?hall= still names another.
export const LOBBY = "";

// TITLE: the page's heading and its tab's title on this site ("DOOM"); with one, the lobby's greeting speaks of the
// site's free games and not of Wing Commander.  Empty: Wing Commander, the page's own.
export const TITLE = "";

// SPLIT_SITE: where a split screen's second game comes from (Wing Commander's and Privateer's, /dosbox?split, and
// Terminal Velocity's, /tv's Split screen): the address of web/splitframe/index.html served from ANOTHER site, which
// loads this page from here as it is (nothing there to keep up to date).  A frame of another site runs in a process of
// its own, so the two games run on two cores; from this site both would share one thread (Privateer split that way: 36%
// of real time).  Empty, or out of reach: both games from this site.
export const SPLIT_SITE = "";

// SPLIT_SITE_GAMES: the games whose second game comes from SPLIT_SITE ("wc1", "wc2", "priv", "tv"); a game left out
// has both its games from this site (one site alone, as before 2026-12-10: Wing Commander 1 and 2 keep their 20 and 15
// frames a second that way, Privateer does not).  A link's ?splitsite=self has every game from this site for that
// visit, ?splitsite=<address> every game from there.
export const SPLIT_SITE_GAMES = [];
