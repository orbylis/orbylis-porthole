/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * PortholeVncSession against a real VNC server (libvncserver) in this process.
 */
#include <stdio.h>
#include <string.h>

#include <rfb/rfb.h>

#include "porthole-vnc.h"

#define WIDTH 320
#define HEIGHT 200

static struct
{
  GMutex lock;
  int x, y, buttons;
  guint key;
  gboolean key_down;
  char text[64];
} seen;

typedef struct
{
  gboolean connected, ended;
  int frames, reason;
  char *clipboard;
} Client;

static void
on_pointer (int buttons, int x, int y, rfbClientPtr client)
{
  g_mutex_lock (&seen.lock);
  seen.buttons = buttons;
  seen.x = x;
  seen.y = y;
  g_mutex_unlock (&seen.lock);
}

static void
on_key (rfbBool down, rfbKeySym key, rfbClientPtr client)
{
  g_mutex_lock (&seen.lock);
  seen.key = key;
  seen.key_down = down;
  g_mutex_unlock (&seen.lock);
}

static void
on_cut_text (char *text, int length, rfbClientPtr client)
{
  g_mutex_lock (&seen.lock);
  g_strlcpy (seen.text, text, MIN ((gsize) length + 1, sizeof seen.text));
  g_mutex_unlock (&seen.lock);
}

static rfbScreenInfoPtr
start_server (char **passwords)
{
  rfbScreenInfoPtr screen = rfbGetScreen (NULL, NULL, WIDTH, HEIGHT, 8, 3, 4);

  screen->frameBuffer = g_malloc0 (WIDTH * HEIGHT * 4);
  screen->serverFormat.redShift = 16;
  screen->serverFormat.greenShift = 8;
  screen->serverFormat.blueShift = 0;
  screen->autoPort = TRUE;
  screen->listenInterface = htonl (INADDR_LOOPBACK);
  screen->ipv6port = -1;
  screen->ptrAddEvent = on_pointer;
  screen->kbdAddEvent = on_key;
  screen->setXCutText = on_cut_text;
  screen->deferUpdateTime = 0;
  if (passwords != NULL)
    {
      screen->authPasswdData = passwords;
      screen->passwordCheck = rfbCheckPasswordByList;
    }
  rfbInitServer (screen);
  rfbRunEventLoop (screen, 10000, TRUE);
  return screen;
}

static void on_connected (PortholeSession *s, Client *c) { c->connected = TRUE; }
static void on_frame (PortholeSession *s, Client *c) { c->frames++; }
static void on_clipboard (PortholeSession *s, const char *text, Client *c) { g_set_str (&c->clipboard, text); }
static void on_ended (PortholeSession *s, int reason, const char *message, Client *c)
{
  c->ended = TRUE;
  c->reason = reason;
}

static PortholeSession *
client_to (rfbScreenInfoPtr screen, const char *password, Client *client)
{
  PortholeSession *session = PORTHOLE_SESSION (porthole_vnc_session_new ("127.0.0.1", screen->port, NULL, password));

  g_signal_connect (session, "connected", G_CALLBACK (on_connected), client);
  g_signal_connect (session, "frame", G_CALLBACK (on_frame), client);
  g_signal_connect (session, "clipboard", G_CALLBACK (on_clipboard), client);
  g_signal_connect (session, "ended", G_CALLBACK (on_ended), client);
  porthole_session_start (session);
  return session;
}

#define WAIT_FOR(condition)                                                \
  G_STMT_START {                                                           \
    gint64 deadline = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;       \
    while (!(condition))                                                   \
      {                                                                    \
        g_assert_cmpint (g_get_monotonic_time (), <, deadline);            \
        g_main_context_iteration (NULL, FALSE);                            \
        g_usleep (2000);                                                   \
      }                                                                    \
  } G_STMT_END

static guint32
pixel (PortholeSession *session, int x, int y)
{
  int width, height, stride;
  g_autoptr (GBytes) bytes = porthole_session_snapshot (session, &width, &height, &stride);

  if (bytes == NULL || x >= width || y >= height)
    return 0;
  return *(const guint32 *) ((const guint8 *) g_bytes_get_data (bytes, NULL) + y * stride + x * 4) & 0xffffff;
}

static gboolean
saw (int x, int y, int buttons)
{
  gboolean yes;

  g_mutex_lock (&seen.lock);
  yes = seen.x == x && seen.y == y && seen.buttons == buttons;
  g_mutex_unlock (&seen.lock);
  return yes;
}

static void
test_session (void)
{
  char *passwords[] = { "secret", NULL };
  rfbScreenInfoPtr screen = start_server (passwords);
  Client client = { 0 };
  PortholeSession *session = client_to (screen, "secret", &client);

  WAIT_FOR (client.connected && client.frames > 0);

  /* What the server draws arrives */
  for (int y = 10; y < 20; y++)
    for (int x = 30; x < 40; x++)
      ((guint32 *) screen->frameBuffer)[y * WIDTH + x] = 0x336699;
  rfbMarkRectAsModified (screen, 30, 10, 40, 20);
  WAIT_FOR (pixel (session, 35, 15) == 0x336699);
  g_assert_cmpuint (pixel (session, 5, 5), ==, 0);

  porthole_session_pointer (session, 12, 34, 1);
  WAIT_FOR (saw (12, 34, 1));
  porthole_session_key (session, 'a', 38, TRUE);
  WAIT_FOR (seen.key == 'a' && seen.key_down);
  porthole_session_key (session, 'a', 38, FALSE);
  WAIT_FOR (!seen.key_down);
  porthole_session_type_text (session, "Z");
  WAIT_FOR (seen.key == 'Z' && !seen.key_down);
  porthole_session_set_clipboard (session, "from here");
  WAIT_FOR (strcmp (seen.text, "from here") == 0);
  rfbSendServerCutText (screen, "from there", 10);
  WAIT_FOR (g_strcmp0 (client.clipboard, "from there") == 0);

  porthole_session_close (session);
  g_object_unref (session);
  WAIT_FOR (screen->clientHead == NULL);
  g_free (client.clipboard);
}

static void
test_wrong_password (void)
{
  char *passwords[] = { "secret", NULL };
  rfbScreenInfoPtr screen = start_server (passwords);
  Client client = { 0 };
  PortholeSession *session = client_to (screen, "wrong", &client);

  WAIT_FOR (client.ended);
  g_assert_cmpint (client.reason, ==, PORTHOLE_END_PASSWORD);
  g_assert_false (client.connected);
  porthole_session_close (session);
  g_object_unref (session);
}

static void
test_nobody_there (void)
{
  Client client = { 0 };
  PortholeSession *session = PORTHOLE_SESSION (porthole_vnc_session_new ("127.0.0.1", 1, NULL, NULL));

  g_signal_connect (session, "ended", G_CALLBACK (on_ended), &client);
  porthole_session_start (session);
  WAIT_FOR (client.ended);
  g_assert_cmpint (client.reason, ==, PORTHOLE_END_FAILED);
  porthole_session_close (session);
  g_object_unref (session);
}

/* `vnc-test --serve`: a server with a test picture and no password, to look at the app against */
static void
serve (void)
{
  rfbScreenInfoPtr screen = start_server (NULL);
  guint32 *pixels = (guint32 *) screen->frameBuffer;

  for (int y = 0; y < HEIGHT; y++)
    for (int x = 0; x < WIDTH; x++)
      pixels[y * WIDTH + x] = ((x / 40 + y / 40) % 2 ? 0x3689e6 : 0x9bdb4d);
  rfbMarkRectAsModified (screen, 0, 0, WIDTH, HEIGHT);
  printf ("%d\n", screen->port);
  fflush (stdout);
  g_usleep (120 * G_USEC_PER_SEC);
}

int
main (int argc, char **argv)
{
  if (argc > 1 && strcmp (argv[1], "--serve") == 0)
    {
      serve ();
      return 0;
    }

  g_test_init (&argc, &argv, NULL);
  rfbLogEnable (FALSE);
  g_test_add_func ("/porthole/vnc/session", test_session);
  g_test_add_func ("/porthole/vnc/wrong-password", test_wrong_password);
  g_test_add_func ("/porthole/vnc/nobody-there", test_nobody_there);
  return g_test_run ();
}
