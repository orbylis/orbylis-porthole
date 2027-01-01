/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * The video connection: WebRTC to a computer that speaks TailRemote's protocol (its signalling over HTTPS, its input
 * messages on data channels). Written from how that protocol behaves on the wire.
 */
#pragma once

#include "porthole-session.h"

G_BEGIN_DECLS

#define PORTHOLE_TYPE_STREAM_SESSION (porthole_stream_session_get_type ())
G_DECLARE_FINAL_TYPE (PortholeStreamSession, porthole_stream_session, PORTHOLE, STREAM_SESSION, PortholeSession)

/* Where to connect. Either `host` and `port` (HTTPS) or `socket`, a Unix socket leading to a paired computer, where
 * no certificate or password is involved. `user` with `code` signs in to an Orbylis computer with a password; `code`
 * alone is the access code of a TailRemote computer in LAN / VPN mode. `fingerprint` is the certificate accepted for
 * it; `display` is NULL for the main one. `width` x `height` is the most picture wanted, `scale` this monitor's. */
PortholeStreamSession *porthole_stream_session_new (const char *host, int port, const char *socket, const char *user,
                                                    const char *code, const char *fingerprint, const char *display,
                                                    int fps, int width, int height, double scale,
                                                    gboolean hdr);

/* The picture, a GdkPaintable; make the session on the main thread */
GObject *porthole_stream_session_get_paintable (PortholeStreamSession *self);

/* The other computer's screens, as "id\tname" lines, and the one being shown; known once connected */
char **porthole_stream_session_get_displays (PortholeStreamSession *self);
char *porthole_stream_session_get_display (PortholeStreamSession *self);

/* "H264 1280x800 60 fps", for the statistics overlay; the frame count is since the last call */
char *porthole_stream_session_describe (PortholeStreamSession *self);

/* The DOM KeyboardEvent.code of an XKB keycode, or NULL */
const char *porthole_stream_key_code (guint keycode);

G_END_DECLS
