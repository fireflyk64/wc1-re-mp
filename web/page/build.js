// This page's build, and another page's against it (the user, 2026-11-17: "assuming we have older retrovega players
// with un-updated browsers who haven't reloaded paired with newer players ... Can we detect it somehow in the lobby
// and advise the older players to reload").  Two pages fly together only as the same build: the game's data and
// logic step in lockstep on every machine, and a page left open across a deploy keeps its old ones until it is
// reloaded.  scripts/build-web.sh writes the line below into the copy it deploys: the commit ("+" for a tree with
// changes) and the moment of the build, in seconds.  A page served from the tree says "dev" and is never compared.
export const PAGE_BUILD = { id: "dev", at: 0 };

// The site within the origin this page is (/dosbox/, /terrain/: the terrain branch's playtest copy is another game
// for now, on the same lobby): its base's folder, the one-game pages' (/raptor/ and the like, whose <base> is
// /dosbox/: scripts/make-quick-pages.py) /dosbox/'s, since they are its build.
export const PAGE_SITE = typeof document !== "undefined" ? new URL(".", document.baseURI).pathname
  : typeof location !== "undefined" ? location.pathname.replace(/[^/]*$/, "") : "/";   // (no location: node's tests)

// What a hello says of its page: put into the lobby's and the room's hellos.
// (wc1-re's page: its game is wc1-re's port, which flies the hooks' protocol with dosbox3d's pages and the native
// port alike, so it says what the native port says, "dev", which no page compares, and compares nothing either.)
export const buildFields = () => ({ build: "dev" });

// Another page's build, from its hello, against this one: "same"; "newer" or "older" (theirs, the same site);
// "site" (another site's page); "none" (it said nothing: a page from before builds were compared, of this site and
// older, or another site's that does not compare yet; it hears nothing of ours but the chat).  A "dev" page on either
// side is "same".
export function compareBuild() {
  return "same";
}

// How to reload for certain (a plain reload may keep a page's files from the cache a while).
export const RELOAD_HOW = "reload with Ctrl+Shift+R (Cmd+Shift+R on a Mac)";
