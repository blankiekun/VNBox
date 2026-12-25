# Ways each feature can break (written before reading the code)
A. Opening a game folder
 A1 one file can't be opened at mount (deleted, locked, permission) -> only it is missing, named to the player, game mounts
 A2 one subfolder's listing throws half way -> the rest mounts
 A3 a file changes/vanishes after mount -> EIO for it alone; later read works again
 A4 Shift_JIS / NFD / escaped names, name illegal for the guest
 A5 no memory for an eager read -> file read lazily, not a failed mount
 A6 sab worker dies at mount or in play -> no infinite Atomics.wait; error returned; told
B. Saves
 B1 one corrupt record in IndexedDB -> other saves restored, player told which one, saving works
 B2 one file can't be stored -> others are stored
 B3 page closed / crash in the middle of a persist -> old or new save, never half, never neither
 B4 store made by an older version (schema, fields missing) -> still loads
 B5 quota full then freed -> told, retried, stored
 B6 second tab open
 B7 no memory while reading a save
C. Root/overlay zip cache in OPFS
 C1 download cut short -> not used as whole; next start downloads again
 C2 cached copy truncated/corrupt -> thrown away and fetched again
 C3 two tabs download at once
 C4 quota full -> still plays
D. Text hooks
 D1 script throws while attaching -> game runs, other scripts attach, told
 D2 onEnter throws on one line -> next line still arrives, not a flood of messages
 D3 hook never fires -> told, not silent
 D4 fires twice / redraw -> one line
 D5 broken Shift_JIS (half a character, invalid bytes) -> rest of the line arrives
 D6 two scripts, one bad URL/404 -> the other works
 D7 onLeave without onEnter, unload then load again
E. Movies
 E1 file missing/corrupt -> game goes on, told, next movie plays
 E2 decoder fails to load -> movie ends, next try loads it again
 E3 no memory for the decoder / stream
 E4 audio context refused -> picture plays
F. Audio: worklet dies in play -> falls back; device reopened works
G. Boot page: zip missing / corrupt / HTML in its place; disc missing; retry
H. Zip reading in the engine: one damaged entry -> that file errors, others read; truncated directory
I. Engine files: Shift_JIS CUE, odd sector size, truncated image
J. Host-code hooks: engine build not known, function patched by game, hostile sizes
