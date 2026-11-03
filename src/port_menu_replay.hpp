/*
 * The replays' part of the Versus tab (lane OV5, docs/versus-online.md "Replays"): the list in the normal game, [Save replay] on the
 * end and closed screens, the playback's own panel and its line over the game. Drawn by port_menu_versus.cpp.
 */
#ifndef PORT_MENU_REPLAY_HPP
#define PORT_MENU_REPLAY_HPP

namespace menu {

void draw_replay_list();            /* the normal game's Versus tab: saved and recent replays, Watch and Delete */
void draw_replay_save(bool closed); /* the end and closed screens of a session: where the replay is, [Save replay], the desync report */
bool draw_replay_playback();        /* a playback (--replay): the panel instead of the lobby's; false when no playback runs */
void draw_replay_overlay();         /* a playback: one line over the game */

} // namespace menu

#endif
