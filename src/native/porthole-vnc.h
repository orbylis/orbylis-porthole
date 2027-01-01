/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */
#pragma once

#include "porthole-session.h"

G_BEGIN_DECLS

#define PORTHOLE_TYPE_VNC_SESSION (porthole_vnc_session_get_type ())
G_DECLARE_FINAL_TYPE (PortholeVncSession, porthole_vnc_session, PORTHOLE, VNC_SESSION, PortholeSession)

PortholeVncSession *porthole_vnc_session_new (const char *host, int port, const char *user, const char *password);

G_END_DECLS
