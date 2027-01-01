/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */
#pragma once

#include "porthole-session.h"

G_BEGIN_DECLS

#define PORTHOLE_TYPE_RDP_SESSION (porthole_rdp_session_get_type ())
G_DECLARE_FINAL_TYPE (PortholeRdpSession, porthole_rdp_session, PORTHOLE, RDP_SESSION, PortholeSession)

/* `fingerprint` is the certificate the person has accepted for this computer, or NULL */
PortholeRdpSession *porthole_rdp_session_new (const char *host, int port, const char *user, const char *domain,
                                              const char *password, const char *fingerprint,
                                              int width, int height);

G_END_DECLS
