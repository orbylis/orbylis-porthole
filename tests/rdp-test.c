/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * PortholeRdpSession against a real RDP server, named by PORTHOLE_RDP_TEST_PORT (on 127.0.0.1), PORTHOLE_RDP_TEST_USER
 * and PORTHOLE_RDP_TEST_PASSWORD_FILE. Skipped without them.
 */
#include <stdio.h>
#include <stdlib.h>

#include "porthole-rdp.h"

typedef struct
{
  gboolean connected, ended;
  int frames, reason;
  char *message;
} Client;

static int port;
static const char *user;
static char *password;

static void on_connected (PortholeSession *s, Client *c) { c->connected = TRUE; }
static void on_frame (PortholeSession *s, Client *c) { c->frames++; }
static void on_ended (PortholeSession *s, int reason, const char *message, Client *c)
{
  c->ended = TRUE;
  c->reason = reason;
  g_set_str (&c->message, message);
}

static PortholeSession *
connect_with (const char *pass, const char *fingerprint, Client *client)
{
  PortholeSession *session = PORTHOLE_SESSION (porthole_rdp_session_new ("127.0.0.1", port, user, NULL, pass,
                                                                         fingerprint, 1280, 800));

  g_signal_connect (session, "connected", G_CALLBACK (on_connected), client);
  g_signal_connect (session, "frame", G_CALLBACK (on_frame), client);
  g_signal_connect (session, "ended", G_CALLBACK (on_ended), client);
  porthole_session_start (session);
  return session;
}

#define WAIT_FOR(condition)                                                \
  G_STMT_START {                                                           \
    gint64 deadline = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;       \
    while (!(condition))                                                   \
      {                                                                    \
        if (client.ended)                                                  \
          g_error ("ended (%d): %s", client.reason, client.message);       \
        g_assert_cmpint (g_get_monotonic_time (), <, deadline);            \
        g_main_context_iteration (NULL, FALSE);                            \
        g_usleep (2000);                                                   \
      }                                                                    \
  } G_STMT_END

#define WAIT_FOR_END()                                                     \
  G_STMT_START {                                                           \
    gint64 deadline = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;       \
    while (!client.ended)                                                  \
      {                                                                    \
        g_assert_cmpint (g_get_monotonic_time (), <, deadline);            \
        g_main_context_iteration (NULL, FALSE);                            \
        g_usleep (2000);                                                   \
      }                                                                    \
  } G_STMT_END

static void
close_session (PortholeSession *session, Client *client)
{
  porthole_session_close (session);
  g_object_unref (session);
  g_clear_pointer (&client->message, g_free);
}

static int
picture_width (PortholeSession *session)
{
  int width = 0, height, stride;
  g_autoptr (GBytes) bytes = porthole_session_snapshot (session, &width, &height, &stride);

  return bytes != NULL ? width : 0;
}

static void
test_session (void)
{
  g_autofree char *fingerprint = NULL;
  Client client = { 0 };
  PortholeSession *session;

  if (port == 0)
    {
      g_test_skip ("no RDP server named");
      return;
    }

  /* A certificate we do not know ends the connection and says which it is */
  session = connect_with (password, NULL, &client);
  WAIT_FOR_END ();
  g_assert_cmpint (client.reason, ==, PORTHOLE_END_CERTIFICATE);
  g_assert_false (client.connected);
  fingerprint = g_strdup (client.message);
  g_test_message ("fingerprint %s", fingerprint);
  close_session (session, &client);

  client = (Client) { 0 };
  session = connect_with ("not the password", fingerprint, &client);
  WAIT_FOR_END ();
  g_test_message ("wrong password: %d %s", client.reason, client.message);
  g_assert_cmpint (client.reason, ==, PORTHOLE_END_PASSWORD);
  close_session (session, &client);

  client = (Client) { 0 };
  session = connect_with (password, fingerprint, &client);
  WAIT_FOR (client.connected && client.frames > 0);
  g_assert_cmpint (picture_width (session), ==, 1280);

  porthole_session_pointer (session, 100, 100, 0);
  porthole_session_key (session, 0xffe1 /* Shift_L */, 50, TRUE);
  porthole_session_key (session, 0xffe1, 50, FALSE);

  /* The remote desktop follows the window's size */
  porthole_session_resize (session, 1600, 900);
  WAIT_FOR (picture_width (session) == 1600);

  close_session (session, &client);
}

int
main (int argc, char **argv)
{
  const char *value = g_getenv ("PORTHOLE_RDP_TEST_PORT");
  const char *file = g_getenv ("PORTHOLE_RDP_TEST_PASSWORD_FILE");

  g_test_init (&argc, &argv, NULL);
  if (value != NULL && file != NULL && g_file_get_contents (file, &password, NULL, NULL))
    {
      port = atoi (value);
      user = g_getenv ("PORTHOLE_RDP_TEST_USER");
      g_strstrip (password);
    }
  /* `rdp-test --shot FILE FINGERPRINT`: save the server's picture as raw B8G8R8X8, to look at */
  if (argc > 3 && strcmp (argv[1], "--shot") == 0)
    {
      Client client = { 0 };
      PortholeSession *session = connect_with (password, argv[3], &client);
      int width, height, stride;
      g_autoptr (GBytes) bytes = NULL;

      WAIT_FOR (client.connected && client.frames > 0);
      for (int i = 0; i < 4000; i++)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (3000);
        }
      bytes = porthole_session_snapshot (session, &width, &height, &stride);
      g_file_set_contents (argv[2], g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes), NULL);
      printf ("%d %d %d\n", width, height, stride);
      close_session (session, &client);
      return 0;
    }

  /* `rdp-test --hands FINGERPRINT ACTION...`: work the test desktop. Actions: click:X,Y, type:TEXT, enter,
   * wait:SECONDS, down:KEYCODE, up:KEYCODE, shot:FILE (raw, its size printed). */
  if (argc > 3 && strcmp (argv[1], "--hands") == 0)
    {
      Client client = { 0 };
      PortholeSession *session = connect_with (password, argv[2], &client);

      WAIT_FOR (client.connected && client.frames > 0);
      for (char **action = argv + 3; *action != NULL; action++)
        {
          const char *value = strchr (*action, ':') != NULL ? strchr (*action, ':') + 1 : "";
          double seconds = 0.4;
          int x, y, width, height, stride;

          if (g_str_has_prefix (*action, "click:") && sscanf (value, "%d,%d", &x, &y) == 2)
            {
              porthole_session_pointer (session, x, y, 0);
              porthole_session_pointer (session, x, y, 1);
              porthole_session_pointer (session, x, y, 0);
            }
          else if (g_str_has_prefix (*action, "type:"))
            porthole_session_type_text (session, value);
          else if (strcmp (*action, "enter") == 0)
            {
              porthole_session_key (session, 0xff0d, 36, TRUE);
              porthole_session_key (session, 0xff0d, 36, FALSE);
            }
          else if (g_str_has_prefix (*action, "down:") || g_str_has_prefix (*action, "up:"))
            porthole_session_key (session, 0, atoi (value), (*action)[0] == 'd');
          else if (g_str_has_prefix (*action, "wait:"))
            seconds = g_ascii_strtod (value, NULL);
          for (gint64 end = g_get_monotonic_time () + seconds * G_USEC_PER_SEC; g_get_monotonic_time () < end;)
            {
              g_main_context_iteration (NULL, FALSE);
              g_usleep (3000);
            }
          if (g_str_has_prefix (*action, "shot:"))
            {
              g_autoptr (GBytes) bytes = porthole_session_snapshot (session, &width, &height, &stride);

              g_file_set_contents (value, g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes), NULL);
              printf ("%s %d %d %d\n", value, width, height, stride);
              fflush (stdout);
            }
        }
      close_session (session, &client);
      return 0;
    }

  g_test_add_func ("/porthole/rdp/session", test_session);
  return g_test_run ();
}
