/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * A remote desktop connection that runs on a thread of its own. The protocol (RDP, VNC) is a subclass. The main loop
 * only ever sees signals and a copy of the picture; everything it asks of the connection is queued for that thread.
 */
#pragma once

#include <glib-object.h>

G_BEGIN_DECLS

#define PORTHOLE_TYPE_SESSION (porthole_session_get_type ())
G_DECLARE_DERIVABLE_TYPE (PortholeSession, porthole_session, PORTHOLE, SESSION, GObject)

typedef enum
{
  PORTHOLE_END_CLOSED,      /* the other side or we ended it */
  PORTHOLE_END_FAILED,      /* could not connect, or the connection broke */
  PORTHOLE_END_PASSWORD,    /* a user name or password is needed, or was refused */
  PORTHOLE_END_CERTIFICATE  /* unknown certificate: the message is its fingerprint */
} PortholeEnd;

typedef enum
{
  PORTHOLE_COMMAND_POINTER,
  PORTHOLE_COMMAND_SCROLL,
  PORTHOLE_COMMAND_KEY,
  PORTHOLE_COMMAND_TEXT,
  PORTHOLE_COMMAND_CLIPBOARD,
  PORTHOLE_COMMAND_RESIZE
} PortholeCommandType;

typedef struct
{
  PortholeCommandType type;
  int x, y;              /* position, or size for a resize */
  guint buttons;         /* bit 0 left, 1 middle, 2 right, 3 back, 4 forward */
  double dx, dy;         /* scroll, in steps */
  guint keyval, keycode;
  gboolean pressed;
  char *text;
} PortholeCommand;

struct _PortholeSessionClass
{
  GObjectClass parent_class;

  /* On the session's thread: connect, serve until porthole_session_quitting (), and report the end */
  void (*run) (PortholeSession *self);
  /* On any thread: make a blocking connection attempt give up */
  void (*interrupt) (PortholeSession *self);
};

void porthole_session_start (PortholeSession *self);
void porthole_session_close (PortholeSession *self);

void porthole_session_pointer (PortholeSession *self, int x, int y, guint buttons);
void porthole_session_scroll (PortholeSession *self, int x, int y, double dx, double dy);
void porthole_session_key (PortholeSession *self, guint keyval, guint keycode, gboolean pressed);
void porthole_session_type_text (PortholeSession *self, const char *text);
void porthole_session_set_clipboard (PortholeSession *self, const char *text);
void porthole_session_resize (PortholeSession *self, int width, int height);

/* The picture as B8G8R8X8, or NULL before there is one */
GBytes *porthole_session_snapshot (PortholeSession *self, int *width, int *height, int *stride);

/* For subclasses, on the session's thread */
gboolean porthole_session_quitting (PortholeSession *self);
int porthole_session_wake_fd (PortholeSession *self);
PortholeCommand *porthole_session_next_command (PortholeSession *self);
void porthole_command_free (PortholeCommand *command);
/* Copies the rectangle of `data` (the whole picture, B8G8R8X8) that changed */
void porthole_session_update (PortholeSession *self, const guint8 *data, int width, int height, int stride,
                              int x, int y, int w, int h);
void porthole_session_emit_connected (PortholeSession *self);
void porthole_session_emit_clipboard (PortholeSession *self, const char *text);
void porthole_session_emit_ended (PortholeSession *self, PortholeEnd reason, const char *message);

G_END_DECLS
