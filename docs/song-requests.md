# Song requests (guest wish page)

Guests on the same network open a tiny web page, type a title and artist, and the wish shows up in
BrockDJ: **Quick access (pull-down) → Requests**. Every wish is kept, also when the song is not in the
library. Mark it *In library*, *Not in library*, *Played* or remove it. The same wish from several guests
raises a counter (`×3`) instead of adding lines.

## Switching it on

Off by default. Open the Requests panel and turn on **Accept requests**. The panel shows the address
guests open (for example `http://192.168.1.20:8080`). **Open** pauses taking wishes without stopping the
page. The list survives a restart (`song-requests.json` in the app config folder; guest addresses are
never written to it).

Default port is **8080**. Port 80 works on Windows and macOS; on Linux ports below 1024 need special
rights (`sudo setcap cap_net_bind_service=+ep <binary>` or a redirect), so the panel says so when it
cannot bind.

## What guests see

The page lists "Your requests" with the state of each wish, from the moment it arrives:
received, **We have it!** (in the library), **not in the library**, **has been played**, **will not be
played**. It reloads itself every 20 s while something is still open (and once, two seconds after sending),
so there is no script and no connection kept open. A guest only sees their own wishes (told apart by
address; someone who asked for the same song sees it as theirs too). What you press in the Requests panel
shows up on their phone within seconds.

## Matching with your library

BrockDJ looks every wish up in the library, in any word order and with typos: `guetta dangerous`,
`dangerous david gueta`, `daft pnk one more tim` and `Beyonce Halo` all find the right track. Rare words
(an artist) count more than common ones, accents and filler words (`feat`, `the`, `bitte`) are ignored,
and one word alone never counts as "found" (it only suggests).

* Clearly one song: the wish gets **In library** and the track attached (`→ David Guetta – Dangerous`).
* Probably, not sure: the wish stays new with "Did you mean ...", one tap on **Yes, that one** confirms.
* Nothing close: **Not in library**. What you set by hand is never overwritten; the rest is looked up
  again whenever the library changes.

**Modes** (Requests panel):

* *Collect everything*: every wish is kept as typed and matched afterwards (the guest only sees "thanks").
* *Library only*: the guest is told at once whether you have the song. A sure match is taken under its
  real name, a doubtful one is offered as buttons, an unknown one is refused (and not saved). Searching is
  limited to one lookup per guest every 1.5 s. If the library has not been read yet, the page takes wishes
  as typed.

The index is built on a lowest-priority thread and swapped in whole; a search over 60,000 tracks takes a
fraction of a second and runs on the server thread, never near the audio.

## Audio first

* Nothing listens while the feature is off.
* The server runs on its own thread with the lowest priority; it never touches the audio thread.
* The page is one static HTML document, about 2 KB, without scripts or external files.
* Hard limits: 24 connections, 8 KB headers, 1 KB body, 5 s to send a request; one wish per guest every
  10 s (20 s inside the list), three open wishes per guest, 300 wishes in total.
* Text is cleaned (control and bidi characters removed, length capped) and always HTML-escaped.

The page is plain HTTP for the local network. Do not forward the port to the internet.

## Later

Statuses and `matchedTrackId` are the hook for a matcher (an AI later) that finds the song in the library
and sets *In library*, so the wish is playable at once. A hosted page (e.g. GitHub Pages) could forward
wishes to the same `SongRequestStore::submit`.
