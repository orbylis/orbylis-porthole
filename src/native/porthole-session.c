/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */
#include "porthole-session.h"

#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

typedef struct
{
  GAsyncQueue *commands;
  int wake;
  gint quit;
  gboolean started;

  GMutex lock;
  guint8 *picture;
  int width, height;
  gboolean frame_queued;
} PortholeSessionPrivate;

G_DEFINE_ABSTRACT_TYPE_WITH_PRIVATE (PortholeSession, porthole_session, G_TYPE_OBJECT)

enum { CONNECTED, FRAME, CLIPBOARD, ENDED, N_SIGNALS };
static guint signals[N_SIGNALS];

#define PRIVATE(self) ((PortholeSessionPrivate *) porthole_session_get_instance_private (self))

void
porthole_command_free (PortholeCommand *command)
{
  if (command == NULL)
    return;
  g_free (command->text);
  g_free (command);
}

static void
porthole_session_finalize (GObject *object)
{
  PortholeSessionPrivate *priv = PRIVATE (PORTHOLE_SESSION (object));

  g_async_queue_unref (priv->commands);
  close (priv->wake);
  g_free (priv->picture);
  g_mutex_clear (&priv->lock);
  G_OBJECT_CLASS (porthole_session_parent_class)->finalize (object);
}

static void
porthole_session_class_init (PortholeSessionClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = porthole_session_finalize;

  signals[CONNECTED] = g_signal_new ("connected", PORTHOLE_TYPE_SESSION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 0);
  signals[FRAME] = g_signal_new ("frame", PORTHOLE_TYPE_SESSION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                 G_TYPE_NONE, 0);
  signals[CLIPBOARD] = g_signal_new ("clipboard", PORTHOLE_TYPE_SESSION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[ENDED] = g_signal_new ("ended", PORTHOLE_TYPE_SESSION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                 G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_STRING);
}

static void
porthole_session_init (PortholeSession *self)
{
  PortholeSessionPrivate *priv = PRIVATE (self);

  priv->commands = g_async_queue_new_full ((GDestroyNotify) porthole_command_free);
  priv->wake = eventfd (0, EFD_CLOEXEC | EFD_NONBLOCK);
  g_mutex_init (&priv->lock);
}

static void
wake (PortholeSession *self)
{
  guint64 one = 1;

  if (write (PRIVATE (self)->wake, &one, sizeof one) < 0)
    g_debug ("Could not wake the connection");
}

static gpointer
run_thread (gpointer data)
{
  PortholeSession *self = data;

  PORTHOLE_SESSION_GET_CLASS (self)->run (self);
  g_object_unref (self);
  return NULL;
}

void
porthole_session_start (PortholeSession *self)
{
  PortholeSessionPrivate *priv = PRIVATE (self);

  g_return_if_fail (!priv->started);
  priv->started = TRUE;
  g_thread_unref (g_thread_new ("porthole-session", run_thread, g_object_ref (self)));
}

void
porthole_session_close (PortholeSession *self)
{
  PortholeSessionPrivate *priv = PRIVATE (self);

  if (g_atomic_int_exchange (&priv->quit, 1) == 0)
    {
      if (priv->started && PORTHOLE_SESSION_GET_CLASS (self)->interrupt != NULL)
        PORTHOLE_SESSION_GET_CLASS (self)->interrupt (self);
      wake (self);
    }
}

gboolean
porthole_session_quitting (PortholeSession *self)
{
  return g_atomic_int_get (&PRIVATE (self)->quit) != 0;
}

int
porthole_session_wake_fd (PortholeSession *self)
{
  return PRIVATE (self)->wake;
}

PortholeCommand *
porthole_session_next_command (PortholeSession *self)
{
  PortholeSessionPrivate *priv = PRIVATE (self);
  guint64 count;

  if (read (priv->wake, &count, sizeof count) < 0)
    {
      /* nothing new since the last look; the queue may still hold some */
    }
  return g_async_queue_try_pop (priv->commands);
}

static void
push (PortholeSession *self, PortholeCommand command)
{
  if (porthole_session_quitting (self))
    {
      g_free (command.text);
      return;
    }
  g_async_queue_push (PRIVATE (self)->commands, g_memdup2 (&command, sizeof command));
  wake (self);
}

void
porthole_session_pointer (PortholeSession *self, int x, int y, guint buttons)
{
  push (self, (PortholeCommand) { .type = PORTHOLE_COMMAND_POINTER, .x = x, .y = y, .buttons = buttons });
}

void
porthole_session_scroll (PortholeSession *self, int x, int y, double dx, double dy)
{
  push (self, (PortholeCommand) { .type = PORTHOLE_COMMAND_SCROLL, .x = x, .y = y, .dx = dx, .dy = dy });
}

void
porthole_session_key (PortholeSession *self, guint keyval, guint keycode, gboolean pressed)
{
  push (self, (PortholeCommand) {
    .type = PORTHOLE_COMMAND_KEY, .keyval = keyval, .keycode = keycode, .pressed = pressed
  });
}

void
porthole_session_type_text (PortholeSession *self, const char *text)
{
  push (self, (PortholeCommand) { .type = PORTHOLE_COMMAND_TEXT, .text = g_strdup (text) });
}

void
porthole_session_set_clipboard (PortholeSession *self, const char *text)
{
  push (self, (PortholeCommand) { .type = PORTHOLE_COMMAND_CLIPBOARD, .text = g_strdup (text) });
}

void
porthole_session_resize (PortholeSession *self, int width, int height)
{
  push (self, (PortholeCommand) { .type = PORTHOLE_COMMAND_RESIZE, .x = width, .y = height });
}

/* Signals are raised on the main loop */

typedef struct
{
  PortholeSession *self;
  int signal;
  int reason;
  char *text;
} Event;

static gboolean
deliver (gpointer data)
{
  Event *event = data;
  PortholeSessionPrivate *priv = PRIVATE (event->self);

  if (event->signal == FRAME)
    {
      g_mutex_lock (&priv->lock);
      priv->frame_queued = FALSE;
      g_mutex_unlock (&priv->lock);
    }

  /* After close () the owner wants to hear no more */
  if (!porthole_session_quitting (event->self))
    {
      if (event->signal == CLIPBOARD)
        g_signal_emit (event->self, signals[CLIPBOARD], 0, event->text);
      else if (event->signal == ENDED)
        g_signal_emit (event->self, signals[ENDED], 0, event->reason, event->text);
      else
        g_signal_emit (event->self, signals[event->signal], 0);
    }

  g_object_unref (event->self);
  g_free (event->text);
  g_free (event);
  return G_SOURCE_REMOVE;
}

static void
post (PortholeSession *self, int signal, int reason, const char *text)
{
  Event *event = g_new0 (Event, 1);

  event->self = g_object_ref (self);
  event->signal = signal;
  event->reason = reason;
  event->text = g_strdup (text);
  g_main_context_invoke_full (NULL, G_PRIORITY_DEFAULT, deliver, event, NULL);
}

void
porthole_session_emit_connected (PortholeSession *self)
{
  post (self, CONNECTED, 0, NULL);
}

void
porthole_session_emit_clipboard (PortholeSession *self, const char *text)
{
  post (self, CLIPBOARD, 0, text);
}

void
porthole_session_emit_ended (PortholeSession *self, PortholeEnd reason, const char *message)
{
  post (self, ENDED, reason, message);
}

void
porthole_session_update (PortholeSession *self, const guint8 *data, int width, int height, int stride,
                         int x, int y, int w, int h)
{
  PortholeSessionPrivate *priv = PRIVATE (self);
  gboolean announce;

  if (data == NULL || width <= 0 || height <= 0 || width > 16384 || height > 16384)
    return;

  g_mutex_lock (&priv->lock);
  if (priv->width != width || priv->height != height)
    {
      g_free (priv->picture);
      priv->picture = g_malloc0 ((gsize) width * height * 4);
      priv->width = width;
      priv->height = height;
      x = y = 0;
      w = width;
      h = height;
    }

  /* A server can name a rectangle outside its own picture */
  if (x < 0)
    {
      w += x;
      x = 0;
    }
  if (y < 0)
    {
      h += y;
      y = 0;
    }
  w = MIN (w, width - x);
  h = MIN (h, height - y);

  for (int row = y; w > 0 && row < y + h; row++)
    memcpy (priv->picture + ((gsize) row * width + x) * 4, data + (gsize) row * stride + (gsize) x * 4,
            (gsize) w * 4);

  announce = !priv->frame_queued;
  priv->frame_queued = TRUE;
  g_mutex_unlock (&priv->lock);

  if (announce)
    post (self, FRAME, 0, NULL);
}

GBytes *
porthole_session_snapshot (PortholeSession *self, int *width, int *height, int *stride)
{
  PortholeSessionPrivate *priv = PRIVATE (self);
  GBytes *bytes = NULL;

  g_mutex_lock (&priv->lock);
  if (priv->picture != NULL)
    bytes = g_bytes_new (priv->picture, (gsize) priv->width * priv->height * 4);
  *width = priv->width;
  *height = priv->height;
  *stride = priv->width * 4;
  g_mutex_unlock (&priv->lock);
  return bytes;
}
