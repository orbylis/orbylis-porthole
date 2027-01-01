/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * PortholeStreamSession against a real TailRemote host in LAN / VPN mode on 127.0.0.1, named by
 * PORTHOLE_STREAM_TEST_PORT and PORTHOLE_STREAM_TEST_CODE_FILE. Skipped without them. Needs a display.
 * `stream-test --shot FILE.png FINGERPRINT [ACTION...]` acts there and saves the picture that came. Actions:
 * type:TEXT, enter, clip:TEXT, move:X,Y, click:X,Y, scroll:STEPS, wait:SECONDS.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gtk/gtk.h>

#include "porthole-stream.h"

typedef struct
{
  gboolean connected, ended;
  int reason;
  char *message;
} Client;

static int port;
static char *code;

static void on_connected (PortholeSession *s, Client *c) { c->connected = TRUE; }
static void on_ended (PortholeSession *s, int reason, const char *message, Client *c)
{
  c->ended = TRUE;
  c->reason = reason;
  g_set_str (&c->message, message);
}

static PortholeSession *
connect_with (const char *pass, const char *fingerprint, Client *client)
{
  const char *socket = g_getenv ("PORTHOLE_STREAM_TEST_SOCKET");
  /* Set to sign in as a person, with the password in the code file */
  const char *user = g_getenv ("PORTHOLE_STREAM_TEST_USER");
  PortholeSession *session;
  /* WIDTHxHEIGHT@FPS*SCALE, to try other screens than this */
  const char *screen = g_getenv ("PORTHOLE_STREAM_TEST_SCREEN");
  int width = 1280, height = 720, fps = 60;
  double scale = 1;

  if (screen != NULL)
    sscanf (screen, "%dx%d@%d*%lf", &width, &height, &fps, &scale);
  session = PORTHOLE_SESSION (porthole_stream_session_new ("127.0.0.1", port, socket, user, pass, fingerprint, NULL,
                                                           fps, width, height, scale,
                                                           g_getenv ("PORTHOLE_STREAM_TEST_HDR") != NULL));

  g_signal_connect (session, "connected", G_CALLBACK (on_connected), client);
  g_signal_connect (session, "ended", G_CALLBACK (on_ended), client);
  porthole_session_start (session);
  return session;
}

static void
spin (double seconds)
{
  gint64 deadline = g_get_monotonic_time () + seconds * G_USEC_PER_SEC;

  while (g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
}

static void
wait_for (Client *client, gboolean *flag)
{
  gint64 deadline = g_get_monotonic_time () + 30 * G_USEC_PER_SEC;

  while (!*flag)
    {
      if (client->ended && flag != &client->ended)
        g_error ("ended (%d): %s", client->reason, client->message);
      g_assert_cmpint (g_get_monotonic_time (), <, deadline);
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
}

static void
close_session (PortholeSession *session, Client *client)
{
  porthole_session_close (session);
  /* Its goodbye is said from its own thread */
  spin (1);
  g_object_unref (session);
  g_clear_pointer (&client->message, g_free);
}

/* What colours the picture that arrived is in: its colour space, and the brightest value in it as 10 bit PQ */
static void
report_colors (GskRenderNode *node)
{
  GskRenderNodeType type = gsk_render_node_get_node_type (node);

  if (type == GSK_CONTAINER_NODE)
    for (guint i = 0; i < gsk_container_node_get_n_children (node); i++)
      report_colors (gsk_container_node_get_child (node, i));
  else if (type == GSK_TRANSFORM_NODE)
    report_colors (gsk_transform_node_get_child (node));
  else if (type == GSK_CLIP_NODE)
    report_colors (gsk_clip_node_get_child (node));
  else if (type == GSK_OPACITY_NODE)
    report_colors (gsk_opacity_node_get_child (node));
  else if (type == GSK_TEXTURE_NODE || type == GSK_TEXTURE_SCALE_NODE)
    {
      GdkTexture *texture = type == GSK_TEXTURE_NODE ? gsk_texture_node_get_texture (node)
                                                     : gsk_texture_scale_node_get_texture (node);
      g_autoptr (GdkCicpParams) cicp = gdk_color_state_create_cicp_params (gdk_texture_get_color_state (texture));
      g_autoptr (GdkTextureDownloader) downloader = gdk_texture_downloader_new (texture);
      g_autoptr (GBytes) bytes = NULL;
      int width = gdk_texture_get_width (texture), height = gdk_texture_get_height (texture);
      guint most = 0;
      gsize stride;

      gdk_texture_downloader_set_format (downloader, GDK_MEMORY_R16G16B16);
      gdk_texture_downloader_set_color_state (downloader, gdk_color_state_get_rec2100_pq ());
      bytes = gdk_texture_downloader_download_bytes (downloader, &stride);
      for (int y = 0; y < height; y += 2)
        {
          const guint16 *row = (const guint16 *) ((const guint8 *) g_bytes_get_data (bytes, NULL) + y * stride);

          for (int x = 0; x < width * 3; x++)
            most = MAX (most, (guint) (row[x] >> 6));
        }
      printf ("picture: primaries %u, transfer %u, brightest %u of 1023 in PQ\n",
              cicp != NULL ? gdk_cicp_params_get_color_primaries (cicp) : 0,
              cicp != NULL ? gdk_cicp_params_get_transfer_function (cicp) : 0, most);
    }
}

static void
save (PortholeSession *session, const char *path)
{
  GdkPaintable *paintable = GDK_PAINTABLE (porthole_stream_session_get_paintable (PORTHOLE_STREAM_SESSION (session)));
  g_autoptr (GdkPaintable) image = gdk_paintable_get_current_image (paintable);
  int width = gdk_paintable_get_intrinsic_width (image), height = gdk_paintable_get_intrinsic_height (image);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  g_autoptr (GskRenderNode) node = NULL;
  g_autoptr (GdkTexture) texture = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GskRenderer) renderer = gsk_cairo_renderer_new ();

  gdk_paintable_snapshot (image, snapshot, width, height);
  node = gtk_snapshot_free_to_node (snapshot);
  g_assert_nonnull (node);
  report_colors (node);
  g_assert_true (gsk_renderer_realize_for_display (renderer, gdk_display_get_default (), &error));
  texture = gsk_renderer_render_texture (renderer, node, NULL);
  g_assert_true (gdk_texture_save_to_png (texture, path));
  gsk_renderer_unrealize (renderer);
}

static void
test_session (void)
{
  g_autofree char *fingerprint = NULL, *described = NULL;
  g_auto (GStrv) displays = NULL;
  Client client = { 0 };
  PortholeSession *session;

  if (port == 0)
    {
      g_test_skip ("no TailRemote host named");
      return;
    }

  session = connect_with (code, NULL, &client);
  wait_for (&client, &client.ended);
  g_assert_cmpint (client.reason, ==, PORTHOLE_END_CERTIFICATE);
  fingerprint = g_strdup (client.message);
  g_test_message ("fingerprint %s", fingerprint);
  close_session (session, &client);

  client = (Client) { 0 };
  session = connect_with ("WRONG1", fingerprint, &client);
  wait_for (&client, &client.ended);
  g_test_message ("wrong code: %d %s", client.reason, client.message);
  g_assert_cmpint (client.reason, ==, PORTHOLE_END_PASSWORD);
  close_session (session, &client);

  client = (Client) { 0 };
  session = connect_with (code, fingerprint, &client);
  wait_for (&client, &client.connected);
  displays = porthole_stream_session_get_displays (PORTHOLE_STREAM_SESSION (session));
  g_assert_cmpint (g_strv_length (displays), >=, 1);
  g_test_message ("screen %s", displays[0]);
  g_free (porthole_stream_session_describe (PORTHOLE_STREAM_SESSION (session)));
  /* Something has to move for frames to be sent */
  for (int i = 0; i < 100; i++)
    {
      porthole_session_pointer (session, 200 + i * 5, 200 + i * 2, 0);
      spin (0.02);
    }
  described = porthole_stream_session_describe (PORTHOLE_STREAM_SESSION (session));
  g_test_message ("%s", described);
  g_assert_false (client.ended);
  close_session (session, &client);
}

static void on_clipboard (PortholeSession *s, const char *text, gpointer data) { printf ("clipboard: %s\n", text); }

static int
drive (const char *fingerprint, const char *shot, char **actions)
{
  Client client = { 0 };
  PortholeSession *session = connect_with (code, fingerprint, &client);
  g_autofree char *described = NULL;
  int x = 0, y = 0;

  g_signal_connect (session, "clipboard", G_CALLBACK (on_clipboard), NULL);
  wait_for (&client, &client.connected);
  g_free (porthole_stream_session_describe (PORTHOLE_STREAM_SESSION (session)));
  spin (2);
  for (; *actions != NULL; actions++)
    {
      const char *value = strchr (*actions, ':') != NULL ? strchr (*actions, ':') + 1 : "";

      if (g_str_has_prefix (*actions, "type:"))
        porthole_session_type_text (session, value);
      else if (strcmp (*actions, "enter") == 0)
        {
          porthole_session_key (session, 0xff0d, 36, TRUE);
          porthole_session_key (session, 0xff0d, 36, FALSE);
        }
      else if (g_str_has_prefix (*actions, "combo:"))
        {
          /* XKB keycodes, held together: combo:37,50,55 is Ctrl+Shift+V */
          g_auto (GStrv) keys = g_strsplit (value, ",", -1);

          for (int i = 0; keys[i] != NULL; i++)
            porthole_session_key (session, 0, atoi (keys[i]), TRUE);
          for (int i = g_strv_length (keys) - 1; i >= 0; i--)
            porthole_session_key (session, 0, atoi (keys[i]), FALSE);
        }
      else if (strcmp (*actions, "stats") == 0)
        {
          /* Printed now, and the frame rate counted afresh from here */
          g_autofree char *now = porthole_stream_session_describe (PORTHOLE_STREAM_SESSION (session));

          printf ("%s\n", now);
          fflush (stdout);
        }
      else if (g_str_has_prefix (*actions, "clip:"))
        porthole_session_set_clipboard (session, value);
      else if (g_str_has_prefix (*actions, "move:") && sscanf (value, "%d,%d", &x, &y) == 2)
        porthole_session_pointer (session, x, y, 0);
      else if (g_str_has_prefix (*actions, "click:") && sscanf (value, "%d,%d", &x, &y) == 2)
        {
          porthole_session_pointer (session, x, y, 0);
          porthole_session_pointer (session, x, y, 1);
          porthole_session_pointer (session, x, y, 0);
        }
      else if (g_str_has_prefix (*actions, "scroll:"))
        porthole_session_scroll (session, x, y, 0, atoi (value));
      spin (g_str_has_prefix (*actions, "wait:") ? atof (value) : 0.5);
    }
  described = porthole_stream_session_describe (PORTHOLE_STREAM_SESSION (session));
  printf ("%s\n", described);
  save (session, shot);
  close_session (session, &client);
  return 0;
}

int
main (int argc, char **argv)
{
  const char *value = g_getenv ("PORTHOLE_STREAM_TEST_PORT");
  const char *file = g_getenv ("PORTHOLE_STREAM_TEST_CODE_FILE");

  g_test_init (&argc, &argv, NULL);
  /* A host reached over its socket, as a paired computer is, needs no code */
  if (g_getenv ("PORTHOLE_STREAM_TEST_SOCKET") != NULL && argc > 1 && strcmp (argv[1], "--shot") == 0)
    gtk_init ();
  else if (value != NULL && file != NULL && g_file_get_contents (file, &code, NULL, NULL))
    {
      g_strstrip (code);
      if (gtk_init_check ())
        port = atoi (value);
    }

  if (argc > 3 && strcmp (argv[1], "--shot") == 0)
    return drive (argv[3], argv[2], argv + 4);

  g_test_add_func ("/porthole/stream/session", test_session);
  return g_test_run ();
}
