/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

#pragma once

#include <gdk/gdk.h>

/* Whether the compositor shows this monitor with the HDR (PQ) curve. Call on the main thread. */
gboolean porthole_monitor_is_hdr (GdkMonitor *monitor);
