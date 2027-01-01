/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * The session's thread has a main context of its own: HTTPS requests are made from it one after another, the wake
 * descriptor is one of its sources, and what GStreamer's threads report is handed over to it. The picture goes from the
 * decoder to gtk4paintablesink without passing through here.
 */
#include "porthole-stream.h"

#include <math.h>
#include <string.h>

#include <gio/gunixsocketaddress.h>
#include <glib-unix.h>
#include <gst/gst.h>
#include <gst/sdp/sdp.h>
#include <gst/video/video.h>
#include <gst/webrtc/webrtc.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#define OP_MOUSE_MOVE 0x01
#define OP_MOUSE_DOWN 0x02
#define OP_MOUSE_UP 0x03
#define OP_WHEEL 0x04
#define OP_KEY_DOWN 0x05
#define OP_KEY_UP 0x06
#define OP_TEXT 0x07
#define OP_CLIPBOARD_TEXT 0x12
#define WHEEL_PIXELS 0x01
#define WHEEL_HAS_POSITION 0x02
/* The messages carry pixels, and a TailRemote host on Wayland scrolls 0.3 of a unit for each. A wheel's notch there is
 * 15 units. */
#define WHEEL_NOTCH 50.0

struct _PortholeStreamSession
{
  PortholeSession parent_instance;

  char *base, *socket, *user, *code, *fingerprint, *wanted_display;
  double scale;
  int fps, width, height;
  /* The screen here shows HDR; the other computer sends it */
  gboolean hdr, remote_hdr;

  GstElement *pipeline, *webrtc, *video_sink, *video_in;
  GObject *paintable;

  GMainContext *context;
  GMainLoop *loop;
  GCancellable *cancellable;
  SoupSession *soup;
  GObject *input, *mouse;
  char *session_id, *offered_fingerprint;

  guint buttons;
  guint32 sequence;
  int keyframe_tries;

  GMutex lock;
  char **displays;
  char *display;
  char *codec;
  int video_width, video_height;
  gint frames;
  gint64 described_at;
};

G_DEFINE_FINAL_TYPE (PortholeStreamSession, porthole_stream_session, PORTHOLE_TYPE_SESSION)

/* Keys */

const char *
porthole_stream_key_code (guint keycode)
{
  static const struct
  {
    guint keycode;
    const char *code;
  } keys[] = {
    { 9, "Escape" }, { 10, "Digit1" }, { 11, "Digit2" }, { 12, "Digit3" }, { 13, "Digit4" }, { 14, "Digit5" },
    { 15, "Digit6" }, { 16, "Digit7" }, { 17, "Digit8" }, { 18, "Digit9" }, { 19, "Digit0" }, { 20, "Minus" },
    { 21, "Equal" }, { 22, "Backspace" }, { 23, "Tab" }, { 24, "KeyQ" }, { 25, "KeyW" }, { 26, "KeyE" },
    { 27, "KeyR" }, { 28, "KeyT" }, { 29, "KeyY" }, { 30, "KeyU" }, { 31, "KeyI" }, { 32, "KeyO" }, { 33, "KeyP" },
    { 34, "BracketLeft" }, { 35, "BracketRight" }, { 36, "Enter" }, { 37, "ControlLeft" }, { 38, "KeyA" },
    { 39, "KeyS" }, { 40, "KeyD" }, { 41, "KeyF" }, { 42, "KeyG" }, { 43, "KeyH" }, { 44, "KeyJ" }, { 45, "KeyK" },
    { 46, "KeyL" }, { 47, "Semicolon" }, { 48, "Quote" }, { 49, "Backquote" }, { 50, "ShiftLeft" },
    { 51, "Backslash" }, { 52, "KeyZ" }, { 53, "KeyX" }, { 54, "KeyC" }, { 55, "KeyV" }, { 56, "KeyB" },
    { 57, "KeyN" }, { 58, "KeyM" }, { 59, "Comma" }, { 60, "Period" }, { 61, "Slash" }, { 62, "ShiftRight" },
    { 63, "NumpadMultiply" }, { 64, "AltLeft" }, { 65, "Space" }, { 66, "CapsLock" }, { 67, "F1" }, { 68, "F2" },
    { 69, "F3" }, { 70, "F4" }, { 71, "F5" }, { 72, "F6" }, { 73, "F7" }, { 74, "F8" }, { 75, "F9" },
    { 76, "F10" }, { 77, "NumLock" }, { 78, "ScrollLock" }, { 79, "Numpad7" }, { 80, "Numpad8" },
    { 81, "Numpad9" }, { 82, "NumpadSubtract" }, { 83, "Numpad4" }, { 84, "Numpad5" }, { 85, "Numpad6" },
    { 86, "NumpadAdd" }, { 87, "Numpad1" }, { 88, "Numpad2" }, { 89, "Numpad3" }, { 90, "Numpad0" },
    { 91, "NumpadDecimal" }, { 94, "IntlBackslash" }, { 95, "F11" }, { 96, "F12" }, { 97, "IntlRo" },
    { 100, "Convert" }, { 101, "KanaMode" }, { 102, "NonConvert" }, { 104, "NumpadEnter" }, { 105, "ControlRight" },
    { 106, "NumpadDivide" }, { 107, "PrintScreen" }, { 108, "AltRight" }, { 110, "Home" }, { 111, "ArrowUp" },
    { 112, "PageUp" }, { 113, "ArrowLeft" }, { 114, "ArrowRight" }, { 115, "End" }, { 116, "ArrowDown" },
    { 117, "PageDown" }, { 118, "Insert" }, { 119, "Delete" }, { 121, "AudioVolumeMute" },
    { 122, "AudioVolumeDown" }, { 123, "AudioVolumeUp" }, { 125, "NumpadEqual" }, { 127, "Pause" },
    { 132, "IntlYen" }, { 133, "MetaLeft" }, { 134, "MetaRight" }, { 135, "ContextMenu" },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (keys); i++)
    if (keys[i].keycode == keycode)
      return keys[i].code;
  return NULL;
}

/* HTTPS */

static gboolean
accept_certificate (SoupMessage *message, GTlsCertificate *certificate, GTlsCertificateFlags errors, gpointer data)
{
  PortholeStreamSession *self = data;
  g_autoptr (GByteArray) der = NULL;
  g_autofree char *fingerprint = NULL;

  g_object_get (certificate, "certificate", &der, NULL);
  fingerprint = g_compute_checksum_for_data (G_CHECKSUM_SHA256, der->data, der->len);
  if (g_strcmp0 (fingerprint, self->fingerprint) == 0)
    return TRUE;
  g_set_str (&self->offered_fingerprint, fingerprint);
  return FALSE;
}

/* The reply's JSON, or NULL with the status (0 if nothing came back) and what the host said */
static JsonNode *
request (PortholeStreamSession *self, const char *method, const char *path, const char *body, guint *status,
         char **message_out)
{
  g_autofree char *url = g_strconcat (self->base, path, NULL);
  g_autoptr (SoupMessage) message = soup_message_new (method, url);
  g_autoptr (GBytes) reply = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root;

  *status = 0;
  *message_out = NULL;
  if (message == NULL)
    {
      *message_out = g_strdup ("Not an address");
      return NULL;
    }
  g_signal_connect (message, "accept-certificate", G_CALLBACK (accept_certificate), self);
  /* The host only takes changes from its own pages */
  if (strcmp (method, "GET") != 0)
    soup_message_headers_replace (soup_message_get_request_headers (message), "Origin", self->base);
  if (body != NULL)
    {
      g_autoptr (GBytes) bytes = g_bytes_new (body, strlen (body));

      soup_message_set_request_body_from_bytes (message, "application/json", bytes);
    }

  reply = soup_session_send_and_read (self->soup, message, self->cancellable, &error);
  if (reply == NULL)
    {
      *message_out = g_strdup (error->message);
      return NULL;
    }
  *status = soup_message_get_status (message);
  if (!json_parser_load_from_data (parser, g_bytes_get_data (reply, NULL), g_bytes_get_size (reply), NULL)
      || (root = json_parser_get_root (parser)) == NULL)
    {
      *message_out = g_strdup_printf ("Unexpected answer (%u)", *status);
      return NULL;
    }
  if (*status >= 300)
    {
      if (JSON_NODE_HOLDS_OBJECT (root))
        *message_out = g_strdup (json_object_get_string_member_with_default (json_node_get_object (root), "error",
                                                                            "The computer refused"));
      return NULL;
    }
  return json_node_copy (root);
}

static void
quit (PortholeStreamSession *self, PortholeEnd reason, const char *message)
{
  if (self->loop != NULL && !g_main_loop_is_running (self->loop))
    return;
  porthole_session_emit_ended (PORTHOLE_SESSION (self), reason, message);
  if (self->loop != NULL)
    g_main_loop_quit (self->loop);
}

/* Ends the session according to why a request failed */
static void
fail_request (PortholeStreamSession *self, guint status, const char *message)
{
  if (status == 0 && self->offered_fingerprint != NULL
      && g_strcmp0 (self->offered_fingerprint, self->fingerprint) != 0)
    porthole_session_emit_ended (PORTHOLE_SESSION (self), PORTHOLE_END_CERTIFICATE, self->offered_fingerprint);
  else if (status == 401)
    porthole_session_emit_ended (PORTHOLE_SESSION (self), PORTHOLE_END_PASSWORD, message);
  else
    porthole_session_emit_ended (PORTHOLE_SESSION (self), PORTHOLE_END_FAILED, message);
}

static char *
to_json (JsonBuilder *builder)
{
  g_autoptr (JsonNode) root = json_builder_get_root (builder);

  return json_to_string (root, FALSE);
}

static gboolean
sign_in (PortholeStreamSession *self)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) reply = NULL;
  g_autofree char *body = NULL, *message = NULL;
  guint status;

  if (self->code == NULL || self->code[0] == '\0')
    return TRUE;
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "method");
  if (self->user != NULL)
    {
      json_builder_add_string_value (builder, "password");
      json_builder_set_member_name (builder, "user");
      json_builder_add_string_value (builder, self->user);
      json_builder_set_member_name (builder, "password");
    }
  else
    {
      json_builder_add_string_value (builder, "code");
      json_builder_set_member_name (builder, "code");
    }
  json_builder_add_string_value (builder, self->code);
  json_builder_end_object (builder);
  body = to_json (builder);
  reply = request (self, "POST", "/api/auth", body, &status, &message);
  if (reply == NULL)
    fail_request (self, status, message);
  return reply != NULL;
}

static gboolean
choose_display (PortholeStreamSession *self)
{
  g_autofree char *message = NULL;
  g_autoptr (JsonNode) reply = NULL;
  g_autoptr (GStrvBuilder) lines = g_strv_builder_new ();
  JsonArray *displays = NULL;
  const char *chosen = NULL, *primary = NULL, *first = NULL;
  guint status;

  reply = request (self, "GET", "/api/displays", NULL, &status, &message);
  if (reply == NULL)
    {
      fail_request (self, status, message);
      return FALSE;
    }
  if (JSON_NODE_HOLDS_ARRAY (reply))
    displays = json_node_get_array (reply);
  else if (JSON_NODE_HOLDS_OBJECT (reply) && json_object_has_member (json_node_get_object (reply), "displays"))
    displays = json_object_get_array_member (json_node_get_object (reply), "displays");

  for (guint i = 0; displays != NULL && i < json_array_get_length (displays); i++)
    {
      JsonNode *node = json_array_get_element (displays, i);
      JsonObject *display;
      const char *id;
      g_autofree char *line = NULL;

      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      display = json_node_get_object (node);
      id = json_object_get_string_member_with_default (display, "id", NULL);
      if (id == NULL)
        continue;
      line = g_strdup_printf ("%s\t%s", id, json_object_get_string_member_with_default (display, "name", id));
      g_strv_builder_add (lines, line);
      if (first == NULL)
        first = id;
      if (json_object_get_boolean_member_with_default (display, "primary", FALSE))
        primary = id;
      if (g_strcmp0 (id, self->wanted_display) == 0)
        chosen = id;
    }
  if (chosen == NULL)
    chosen = primary != NULL ? primary : first;
  if (chosen == NULL)
    {
      porthole_session_emit_ended (PORTHOLE_SESSION (self), PORTHOLE_END_FAILED, "That computer has no screen to show");
      return FALSE;
    }

  g_mutex_lock (&self->lock);
  g_strfreev (self->displays);
  self->displays = g_strv_builder_end (lines);
  g_set_str (&self->display, chosen);
  g_mutex_unlock (&self->lock);
  return TRUE;
}

/* Data channels */

static gboolean
channel_open (GObject *channel)
{
  GstWebRTCDataChannelState state = GST_WEBRTC_DATA_CHANNEL_STATE_CLOSED;

  if (channel != NULL)
    g_object_get (channel, "ready-state", &state, NULL);
  return state == GST_WEBRTC_DATA_CHANNEL_STATE_OPEN;
}

static void
send_data (GObject *channel, const guint8 *data, gsize length)
{
  if (channel_open (channel))
    {
      g_autoptr (GBytes) bytes = g_bytes_new (data, length);

      gst_webrtc_data_channel_send_data_full (GST_WEBRTC_DATA_CHANNEL (channel), bytes, NULL);
    }
}

static void
send_string (GObject *channel, const char *text)
{
  if (channel_open (channel))
    gst_webrtc_data_channel_send_string_full (GST_WEBRTC_DATA_CHANNEL (channel), text, NULL);
}

static void
put16 (guint8 *at, guint16 value)
{
  value = GUINT16_TO_LE (value);
  memcpy (at, &value, 2);
}

static void
put32 (guint8 *at, guint32 value)
{
  value = GUINT32_TO_LE (value);
  memcpy (at, &value, 4);
}

static void
put_float (guint8 *at, float value)
{
  guint32 bits;

  memcpy (&bits, &value, 4);
  put32 (at, bits);
}

/* A position as a fraction of the picture, in 65535ths */
static guint16
normalized (int at, int size)
{
  if (size <= 1)
    return 0;
  return (guint16) (CLAMP (at, 0, size - 1) * 65535LL / (size - 1));
}

static void
send_pointer (PortholeStreamSession *self, int x, int y, guint buttons)
{
  guint8 move[10] = { OP_MOUSE_MOVE };
  guint changed = buttons ^ self->buttons;
  int width, height;
  guint16 ux, uy;

  g_mutex_lock (&self->lock);
  width = self->video_width;
  height = self->video_height;
  g_mutex_unlock (&self->lock);
  ux = normalized (x, width);
  uy = normalized (y, height);

  put16 (move + 2, ux);
  put16 (move + 4, uy);
  put32 (move + 6, ++self->sequence);
  /* Hovering may be lost and overtaken; a drag may not */
  send_data (buttons == 0 && self->buttons == 0 && channel_open (self->mouse) ? self->mouse : self->input,
             move, sizeof move);

  for (int i = 0; i < 5; i++)
    if (changed & (1u << i))
      {
        guint8 button[11] = { (buttons & (1u << i)) ? OP_MOUSE_DOWN : OP_MOUSE_UP, 0, i };

        put16 (button + 3, ux);
        put16 (button + 5, uy);
        put32 (button + 7, ++self->sequence);
        send_data (self->input, button, sizeof button);
      }
  self->buttons = buttons;
}

static void
send_wheel (PortholeStreamSession *self, int x, int y, double dx, double dy)
{
  guint8 wheel[15] = { OP_WHEEL, 0, WHEEL_PIXELS | WHEEL_HAS_POSITION };

  g_mutex_lock (&self->lock);
  put16 (wheel + 3, normalized (x, self->video_width));
  put16 (wheel + 5, normalized (y, self->video_height));
  g_mutex_unlock (&self->lock);
  put_float (wheel + 7, (float) (dx * WHEEL_NOTCH));
  put_float (wheel + 11, (float) (dy * WHEEL_NOTCH));
  send_data (self->input, wheel, sizeof wheel);
}

static void
send_key (PortholeStreamSession *self, guint keycode, gboolean pressed)
{
  const char *code = porthole_stream_key_code (keycode);
  guint8 frame[4 + 32] = { pressed ? OP_KEY_DOWN : OP_KEY_UP };
  gsize length;

  if (code == NULL || (length = strlen (code)) > sizeof frame - 4)
    return;
  frame[3] = length;
  memcpy (frame + 4, code, length);
  send_data (self->input, frame, 4 + length);
}

static void
send_text (PortholeStreamSession *self, const char *text)
{
  gsize length = strlen (text);
  g_autofree guint8 *frame = NULL;

  if (length == 0 || length > G_MAXUINT16)
    return;
  frame = g_malloc (3 + length);
  frame[0] = OP_TEXT;
  put16 (frame + 1, length);
  memcpy (frame + 3, text, length);
  send_data (self->input, frame, 3 + length);
}

static void
send_clipboard (PortholeStreamSession *self, const char *text)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) reply = NULL;
  g_autofree char *body = NULL, *message = NULL;
  guint status;

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "text");
  json_builder_add_string_value (builder, text);
  json_builder_end_object (builder);
  body = to_json (builder);
  reply = request (self, "POST", "/api/clipboard", body, &status, &message);
  if (reply == NULL)
    g_debug ("The clipboard was not taken: %s", message);
}

static void
fetch_clipboard (PortholeStreamSession *self)
{
  g_autofree char *message = NULL;
  g_autoptr (JsonNode) reply = NULL;
  guint status;

  reply = request (self, "GET", "/api/clipboard", NULL, &status, &message);
  if (reply != NULL && JSON_NODE_HOLDS_OBJECT (reply))
    {
      const char *text = json_object_get_string_member_with_default (json_node_get_object (reply), "text", "");

      if (text[0] != '\0')
        porthole_session_emit_clipboard (PORTHOLE_SESSION (self), text);
    }
}

static gboolean
perform (int fd, GIOCondition condition, gpointer data)
{
  PortholeStreamSession *self = data;
  PortholeCommand *command;

  while ((command = porthole_session_next_command (PORTHOLE_SESSION (self))) != NULL)
    {
      switch (command->type)
        {
        case PORTHOLE_COMMAND_POINTER:
          send_pointer (self, command->x, command->y, command->buttons);
          break;
        case PORTHOLE_COMMAND_SCROLL:
          send_wheel (self, command->x, command->y, command->dx, command->dy);
          break;
        case PORTHOLE_COMMAND_KEY:
          send_key (self, command->keycode, command->pressed);
          break;
        case PORTHOLE_COMMAND_TEXT:
          send_text (self, command->text);
          break;
        case PORTHOLE_COMMAND_CLIPBOARD:
          send_clipboard (self, command->text);
          break;
        case PORTHOLE_COMMAND_RESIZE:
          /* The host is told the most we want when we connect */
          break;
        }
      porthole_command_free (command);
    }
  if (porthole_session_quitting (PORTHOLE_SESSION (self)))
    g_main_loop_quit (self->loop);
  return G_SOURCE_CONTINUE;
}

/* What GStreamer's threads report, handed to ours */

typedef struct
{
  PortholeStreamSession *self;
  GBytes *data;
  char *text;
} Report;

static void
report_free (gpointer data)
{
  Report *report = data;

  g_object_unref (report->self);
  g_clear_pointer (&report->data, g_bytes_unref);
  g_free (report->text);
  g_free (report);
}

static void
hand_over (PortholeStreamSession *self, GSourceFunc function, GBytes *data, const char *text)
{
  Report *report = g_new0 (Report, 1);

  report->self = g_object_ref (self);
  report->data = data != NULL ? g_bytes_ref (data) : NULL;
  report->text = g_strdup (text);
  g_main_context_invoke_full (self->context, G_PRIORITY_DEFAULT, function, report, report_free);
}

static gboolean
on_binary (gpointer data)
{
  Report *report = data;
  PortholeStreamSession *self = report->self;
  gsize length;
  const guint8 *bytes = g_bytes_get_data (report->data, &length);

  if (length >= 6 && bytes[0] == OP_CLIPBOARD_TEXT)
    {
      guint32 size;

      memcpy (&size, bytes + 2, 4);
      size = GUINT32_FROM_LE (size);
      if (bytes[1] & 1)
        fetch_clipboard (self);
      else if (size > 0 && size <= length - 6 && g_utf8_validate ((const char *) bytes + 6, size, NULL))
        {
          g_autofree char *text = g_strndup ((const char *) bytes + 6, size);

          porthole_session_emit_clipboard (PORTHOLE_SESSION (self), text);
        }
    }
  return G_SOURCE_REMOVE;
}

static gboolean
on_word (gpointer data)
{
  Report *report = data;

  if (strcmp (report->text, "session-locked") == 0)
    quit (report->self, PORTHOLE_END_FAILED, "That computer was locked");
  else if (strcmp (report->text, "session-replaced") == 0)
    quit (report->self, PORTHOLE_END_FAILED, "Someone else connected to that computer");
  else if (strcmp (report->text, "session-taken-back") == 0)
    quit (report->self, PORTHOLE_END_FAILED, "Someone used that computer, so it ended the connection");
  return G_SOURCE_REMOVE;
}

static void
on_channel_data (GObject *channel, GBytes *data, PortholeStreamSession *self)
{
  if (data != NULL)
    hand_over (self, on_binary, data, NULL);
}

static void
on_channel_string (GObject *channel, const char *text, PortholeStreamSession *self)
{
  if (text != NULL)
    hand_over (self, on_word, NULL, text);
}

static gboolean
on_lost (gpointer data)
{
  Report *report = data;

  quit (report->self, PORTHOLE_END_CLOSED, report->text);
  return G_SOURCE_REMOVE;
}

static void
on_connection_state (GstElement *webrtc, GParamSpec *pspec, PortholeStreamSession *self)
{
  GstWebRTCPeerConnectionState state;

  g_object_get (webrtc, "connection-state", &state, NULL);
  if (state == GST_WEBRTC_PEER_CONNECTION_STATE_FAILED || state == GST_WEBRTC_PEER_CONNECTION_STATE_CLOSED)
    hand_over (self, on_lost, NULL, "The connection to that computer was lost");
}

/* The media */

static GstPadProbeReturn
on_video (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  PortholeStreamSession *self = data;

  if (info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM)
    {
      GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
      GstCaps *caps;
      GstStructure *structure;
      int width = 0, height = 0;

      if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
        return GST_PAD_PROBE_OK;
      gst_event_parse_caps (event, &caps);
      /* An HDR picture from an Orbylis computer: BT.2020 and PQ, with BT.709's YUV matrix, whatever the stream's
       * own header says (NVENC writes BT.709 for all of it) */
      if (self->remote_hdr)
        {
          GstCaps *told = gst_caps_copy (caps);

          gst_caps_set_simple (told, "colorimetry", G_TYPE_STRING, "2:3:14:7", NULL);
          GST_PAD_PROBE_INFO_DATA (info) = gst_event_new_caps (told);
          gst_event_set_seqnum (GST_PAD_PROBE_INFO_EVENT (info), gst_event_get_seqnum (event));
          gst_caps_unref (told);
          gst_event_unref (event);
          event = GST_PAD_PROBE_INFO_EVENT (info);
          gst_event_parse_caps (event, &caps);
        }
      structure = gst_caps_get_structure (caps, 0);
      gst_structure_get_int (structure, "width", &width);
      gst_structure_get_int (structure, "height", &height);
      g_mutex_lock (&self->lock);
      self->video_width = width;
      self->video_height = height;
      g_mutex_unlock (&self->lock);
    }
  else if (g_atomic_int_add (&self->frames, 1) == 0)
    {
      porthole_session_emit_connected (PORTHOLE_SESSION (self));
    }
  return GST_PAD_PROBE_OK;
}

static void
on_decoded_pad (GstElement *decodebin, GstPad *pad, PortholeStreamSession *self)
{
  g_autoptr (GstCaps) caps = gst_pad_get_current_caps (pad);
  const char *name;

  if (caps == NULL)
    caps = gst_pad_query_caps (pad, NULL);
  name = gst_structure_get_name (gst_caps_get_structure (caps, 0));

  if (g_str_has_prefix (name, "video/"))
    {
      g_autoptr (GstPad) sink = gst_element_get_static_pad (self->video_in, "sink");

      if (gst_pad_is_linked (sink))
        return;
      /* Ten bits go to GTK as they are, which takes NVIDIA's pictures only from ordinary memory */
      if (self->hdr && gst_caps_features_contains (gst_caps_get_features (caps, 0), "memory:CUDAMemory"))
        {
          GstElement *download = gst_element_factory_make ("cudadownload", NULL);

          if (download != NULL)
            {
              g_autoptr (GstPad) in = gst_element_get_static_pad (download, "sink");
              g_autoptr (GstPad) out = gst_element_get_static_pad (download, "src");

              gst_bin_add (GST_BIN (self->pipeline), download);
              gst_pad_link (out, sink);
              gst_element_sync_state_with_parent (download);
              gst_pad_link (pad, in);
              return;
            }
        }
      gst_pad_link (pad, sink);
    }
  else if (g_str_has_prefix (name, "audio/"))
    {
      GstElement *bin = gst_parse_bin_from_description (
        "queue ! audioconvert ! audioresample ! autoaudiosink", TRUE, NULL);
      g_autoptr (GstPad) sink = NULL;

      if (bin == NULL)
        return;
      gst_object_set_name (GST_OBJECT (bin), "audio");
      gst_bin_add (GST_BIN (self->pipeline), bin);
      gst_element_sync_state_with_parent (bin);
      sink = gst_element_get_static_pad (bin, "sink");
      gst_pad_link (pad, sink);
    }
}

static void
on_incoming_pad (GstElement *webrtc, GstPad *pad, PortholeStreamSession *self)
{
  GstElement *decode;
  g_autoptr (GstPad) sink = NULL;

  if (GST_PAD_DIRECTION (pad) != GST_PAD_SRC)
    return;
  decode = gst_element_factory_make ("decodebin", NULL);
  if (decode == NULL)
    return;
  g_signal_connect (decode, "pad-added", G_CALLBACK (on_decoded_pad), self);
  gst_bin_add (GST_BIN (self->pipeline), decode);
  gst_element_sync_state_with_parent (decode);
  sink = gst_element_get_static_pad (decode, "sink");
  gst_pad_link (pad, sink);
}

static gboolean
have_element (const char *name)
{
  g_autoptr (GstElementFactory) factory = gst_element_factory_find (name);

  return factory != NULL;
}

/* What we offer to receive: only what something here can decode */
static GstCaps *
video_caps (void)
{
  GstCaps *caps = gst_caps_new_empty ();
  const struct
  {
    const char *encoding, *extra;
    int payload;
    gboolean offer;
  } codecs[] = {
    /* Orbylis computers send it; others do not know it and answer with another */
    { "AV1", "", 101,
      have_element ("rtpav1depay")
        && (have_element ("nvav1dec") || have_element ("vaav1dec") || have_element ("dav1ddec")
            || have_element ("avdec_av1")) },
    { "H265", "", 96,
      have_element ("nvh265dec") || have_element ("vah265dec") || have_element ("avdec_h265") },
    { "H264", ",packetization-mode=(string)1,profile-level-id=(string)640033,level-asymmetry-allowed=(string)1", 97,
      TRUE },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (codecs); i++)
    {
      g_autofree char *text = NULL;

      if (!codecs[i].offer)
        continue;
      text = g_strdup_printf ("application/x-rtp,media=video,encoding-name=%s,clock-rate=90000,payload=%d"
                              ",rtcp-fb-nack=(boolean)true,rtcp-fb-nack-pli=(boolean)true"
                              ",rtcp-fb-transport-cc=(boolean)true%s",
                              codecs[i].encoding, codecs[i].payload, codecs[i].extra);
      gst_caps_append (caps, gst_caps_from_string (text));
    }
  return caps;
}

static void
add_receiver (PortholeStreamSession *self, GstCaps *caps)
{
  g_autoptr (GstWebRTCRTPTransceiver) transceiver = NULL;

  g_signal_emit_by_name (self->webrtc, "add-transceiver", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, caps,
                         &transceiver);
  /* Ask again for what the network lost */
  if (transceiver != NULL && g_object_class_find_property (G_OBJECT_GET_CLASS (transceiver), "do-nack"))
    g_object_set (transceiver, "do-nack", TRUE, NULL);
  gst_caps_unref (caps);
}

static GObject *
make_channel (PortholeStreamSession *self, const char *name, const char *options)
{
  g_autoptr (GstStructure) config = options != NULL ? gst_structure_from_string (options, NULL) : NULL;
  GObject *channel = NULL;

  g_signal_emit_by_name (self->webrtc, "create-data-channel", name, config, &channel);
  if (channel != NULL)
    {
      g_signal_connect (channel, "on-message-data", G_CALLBACK (on_channel_data), self);
      g_signal_connect (channel, "on-message-string", G_CALLBACK (on_channel_string), self);
    }
  return channel;
}

static GstWebRTCSessionDescription *
create_offer (PortholeStreamSession *self)
{
  GstPromise *promise = gst_promise_new ();
  GstWebRTCSessionDescription *offer = NULL;
  const GstStructure *reply;

  g_signal_emit_by_name (self->webrtc, "create-offer", NULL, promise);
  if (gst_promise_wait (promise) == GST_PROMISE_RESULT_REPLIED
      && (reply = gst_promise_get_reply (promise)) != NULL)
    gst_structure_get (reply, "offer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &offer, NULL);
  gst_promise_unref (promise);
  return offer;
}

static void
apply (PortholeStreamSession *self, const char *signal, GstWebRTCSessionDescription *description)
{
  GstPromise *promise = gst_promise_new ();

  g_signal_emit_by_name (self->webrtc, signal, description, promise);
  gst_promise_wait (promise);
  gst_promise_unref (promise);
}

/* Our side of the offer, with its network addresses in it: the host takes no later ones */
static char *
gather_offer (PortholeStreamSession *self)
{
  GstWebRTCSessionDescription *offer = create_offer (self), *local = NULL;
  gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  GstWebRTCICEGatheringState state = GST_WEBRTC_ICE_GATHERING_STATE_NEW;
  char *sdp = NULL;

  if (offer == NULL)
    return NULL;
  apply (self, "set-local-description", offer);
  gst_webrtc_session_description_free (offer);

  while (state != GST_WEBRTC_ICE_GATHERING_STATE_COMPLETE && g_get_monotonic_time () < deadline
         && !porthole_session_quitting (PORTHOLE_SESSION (self)))
    {
      g_usleep (20000);
      g_object_get (self->webrtc, "ice-gathering-state", &state, NULL);
    }
  g_object_get (self->webrtc, "local-description", &local, NULL);
  if (local != NULL)
    {
      sdp = gst_sdp_message_as_text (local->sdp);
      gst_webrtc_session_description_free (local);
    }
  return sdp;
}

static gboolean
negotiate (PortholeStreamSession *self)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) reply = NULL;
  g_autofree char *sdp = NULL, *body = NULL, *message = NULL, *display = NULL, *client = g_uuid_string_random ();
  const char *answer;
  GstSDPMessage *parsed = NULL;
  GstWebRTCSessionDescription *description;
  guint status;

  sdp = gather_offer (self);
  if (sdp == NULL)
    {
      porthole_session_emit_ended (PORTHOLE_SESSION (self), PORTHOLE_END_FAILED, "Could not prepare the connection");
      return FALSE;
    }
  display = porthole_stream_session_get_display (self);

  json_builder_begin_object (builder);
#define MEMBER(name, kind, value)                  \
  G_STMT_START {                                   \
    json_builder_set_member_name (builder, name);  \
    json_builder_add_##kind##_value (builder, value); \
  } G_STMT_END
  MEMBER ("sdp", string, sdp);
  MEMBER ("displayID", string, display);
  MEMBER ("fps", int, self->fps);
  MEMBER ("audio", boolean, TRUE);
  MEMBER ("showCursor", boolean, TRUE);
  MEMBER ("clientId", string, client);
  MEMBER ("scale", double, self->scale);
  if (self->hdr)
    MEMBER ("hdr", boolean, TRUE);
  if (self->width >= 320 && self->height >= 320)
    {
      MEMBER ("maxWidth", int, self->width);
      MEMBER ("maxHeight", int, self->height);
    }
#undef MEMBER
  json_builder_end_object (builder);
  body = to_json (builder);

  reply = request (self, "POST", "/api/offer", body, &status, &message);
  if (reply == NULL || !JSON_NODE_HOLDS_OBJECT (reply))
    {
      fail_request (self, status, message != NULL ? message : "Unexpected answer");
      return FALSE;
    }
  g_set_str (&self->session_id,
             json_object_get_string_member_with_default (json_node_get_object (reply), "sessionID", NULL));
  answer = json_object_get_string_member_with_default (json_node_get_object (reply), "sdp", NULL);
  if (answer == NULL || gst_sdp_message_new_from_text (answer, &parsed) != GST_SDP_OK)
    {
      porthole_session_emit_ended (PORTHOLE_SESSION (self), PORTHOLE_END_FAILED, "Unexpected answer");
      return FALSE;
    }
  g_debug ("Offer:\n%s\nAnswer:\n%s", sdp, answer);
  self->remote_hdr = self->hdr
                     && json_object_get_boolean_member_with_default (json_node_get_object (reply), "hdr", FALSE);
  description = gst_webrtc_session_description_new (GST_WEBRTC_SDP_TYPE_ANSWER, parsed);
  apply (self, "set-remote-description", description);
  gst_webrtc_session_description_free (description);
  return TRUE;
}

/* Until there is a picture, tell the host we are waiting for a whole one */
static gboolean
ask_for_picture (gpointer data)
{
  PortholeStreamSession *self = data;

  if (g_atomic_int_get (&self->frames) > 0)
    {
      send_string (self->input, "video-ready");
      return G_SOURCE_REMOVE;
    }
  send_string (self->input, "request-keyframe");
  if (++self->keyframe_tries > 30)
    {
      quit (self, PORTHOLE_END_FAILED,
            "No picture arrived. A firewall may be blocking the video between the two computers.");
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

/* A part of the pipeline gave up. Without sound the picture is still worth having. */
static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  PortholeStreamSession *self = data;
  g_autoptr (GError) error = NULL;
  g_autofree char *detail = NULL;

  if (GST_MESSAGE_TYPE (message) != GST_MESSAGE_ERROR)
    return G_SOURCE_CONTINUE;
  gst_message_parse_error (message, &error, &detail);
  g_debug ("%s: %s", error->message, detail);
  for (GstObject *at = GST_MESSAGE_SRC (message); at != NULL; at = GST_OBJECT_PARENT (at))
    if (g_strcmp0 (GST_OBJECT_NAME (at), "audio") == 0)
      {
        g_warning ("No sound: %s", error->message);
        return G_SOURCE_CONTINUE;
      }
  quit (self, PORTHOLE_END_FAILED, error->message);
  return G_SOURCE_CONTINUE;
}

static void
porthole_stream_session_run (PortholeSession *session)
{
  PortholeStreamSession *self = PORTHOLE_STREAM_SESSION (session);
  g_autoptr (SoupCookieJar) cookies = NULL;
  g_autoptr (GSource) wake = NULL, waiting = NULL, errors = NULL;
  g_autoptr (GstBus) bus = NULL;

  if (self->pipeline == NULL || self->webrtc == NULL)
    {
      porthole_session_emit_ended (session, PORTHOLE_END_FAILED, "A media component is missing");
      return;
    }

  g_main_context_push_thread_default (self->context);
  if (self->socket != NULL)
    {
      g_autoptr (GSocketAddress) address = g_unix_socket_address_new (self->socket);

      self->soup = soup_session_new_with_options ("timeout", 40, "remote-connectable", address, NULL);
    }
  else
    {
      /* A host may have to start the person's session before it can answer */
      self->soup = soup_session_new_with_options ("timeout", 40, NULL);
    }
  cookies = soup_cookie_jar_new ();
  soup_session_add_feature (self->soup, SOUP_SESSION_FEATURE (cookies));

  if (porthole_session_quitting (session) || !sign_in (self) || !choose_display (self))
    goto out;

  gst_element_set_state (self->pipeline, GST_STATE_READY);
  add_receiver (self, video_caps ());
  add_receiver (self, gst_caps_from_string (
    "application/x-rtp,media=audio,encoding-name=OPUS,clock-rate=48000,encoding-params=(string)2,payload=111"));
  self->input = make_channel (self, "input", NULL);
  self->mouse = make_channel (self, "mouse", "config,ordered=(boolean)false,max-retransmits=(int)0");
  gst_element_set_state (self->pipeline, GST_STATE_PLAYING);

  if (self->input == NULL || !negotiate (self))
    goto out;

  self->loop = g_main_loop_new (self->context, FALSE);
  wake = g_unix_fd_source_new (porthole_session_wake_fd (session), G_IO_IN);
  g_source_set_callback (wake, G_SOURCE_FUNC (perform), self, NULL);
  g_source_attach (wake, self->context);
  waiting = g_timeout_source_new (500);
  g_source_set_callback (waiting, ask_for_picture, self, NULL);
  g_source_attach (waiting, self->context);
  bus = gst_element_get_bus (self->pipeline);
  errors = gst_bus_create_watch (bus);
  g_source_set_callback (errors, G_SOURCE_FUNC (on_bus), self, NULL);
  g_source_attach (errors, self->context);

  if (!porthole_session_quitting (session))
    g_main_loop_run (self->loop);
  g_source_destroy (wake);
  g_source_destroy (waiting);
  g_source_destroy (errors);

out:
  if (self->session_id != NULL)
    {
      g_autofree char *path = g_strconcat ("/api/sessions/", self->session_id, NULL);
      g_autofree char *message = NULL;
      g_autoptr (JsonNode) reply = NULL;
      guint status;

      /* Say goodbye even though the request that was in the way is cancelled */
      g_cancellable_reset (self->cancellable);
      reply = request (self, "DELETE", path, NULL, &status, &message);
    }
  gst_element_set_state (self->pipeline, GST_STATE_NULL);
  g_clear_object (&self->input);
  g_clear_object (&self->mouse);
  g_clear_object (&self->soup);
  g_main_context_pop_thread_default (self->context);
}

static void
porthole_stream_session_interrupt (PortholeSession *session)
{
  g_cancellable_cancel (PORTHOLE_STREAM_SESSION (session)->cancellable);
}

GObject *
porthole_stream_session_get_paintable (PortholeStreamSession *self)
{
  return self->paintable;
}

char **
porthole_stream_session_get_displays (PortholeStreamSession *self)
{
  char **displays;

  g_mutex_lock (&self->lock);
  displays = self->displays != NULL ? g_strdupv (self->displays) : g_new0 (char *, 1);
  g_mutex_unlock (&self->lock);
  return displays;
}

char *
porthole_stream_session_get_display (PortholeStreamSession *self)
{
  char *display;

  g_mutex_lock (&self->lock);
  display = g_strdup (self->display);
  g_mutex_unlock (&self->lock);
  return display;
}

/* The decoder in use says which codec came, and whether the graphics card is doing the work */
static void
find_decoder (const GValue *item, gpointer data)
{
  GstElement *element = g_value_get_object (item);
  GstElementFactory *factory = gst_element_get_factory (element);
  const char *klass = factory != NULL ? gst_element_factory_get_metadata (factory, GST_ELEMENT_METADATA_KLASS) : NULL;

  if (klass != NULL && strstr (klass, "Decoder") != NULL && strstr (klass, "Video") != NULL)
    g_set_str (data, GST_OBJECT_NAME (factory));
}

char *
porthole_stream_session_describe (PortholeStreamSession *self)
{
  GstIterator *elements = gst_bin_iterate_recurse (GST_BIN (self->pipeline));
  g_autofree char *decoder = NULL;
  gint64 now = g_get_monotonic_time ();
  int frames = g_atomic_int_get (&self->frames);
  int rate = 0, width, height;

  gst_iterator_foreach (elements, find_decoder, &decoder);
  gst_iterator_free (elements);
  g_mutex_lock (&self->lock);
  width = self->video_width;
  height = self->video_height;
  g_mutex_unlock (&self->lock);

  if (self->described_at != 0 && now > self->described_at && frames > 0)
    {
      /* Keep one in the counter: zero means nothing has ever arrived */
      rate = (int) lround ((frames - 1) * (double) G_USEC_PER_SEC / (now - self->described_at));
      g_atomic_int_set (&self->frames, 1);
    }
  self->described_at = now;
  return g_strdup_printf ("%s  %d×%d  %d fps%s", decoder != NULL ? decoder : "…", width, height, rate,
                          self->remote_hdr ? "  HDR" : "");
}

static void
porthole_stream_session_finalize (GObject *object)
{
  PortholeStreamSession *self = PORTHOLE_STREAM_SESSION (object);

  if (self->pipeline != NULL)
    {
      gst_element_set_state (self->pipeline, GST_STATE_NULL);
      gst_object_unref (self->pipeline);
    }
  g_clear_object (&self->paintable);
  g_clear_pointer (&self->loop, g_main_loop_unref);
  g_clear_pointer (&self->context, g_main_context_unref);
  g_clear_object (&self->cancellable);
  g_free (self->base);
  g_free (self->socket);
  g_free (self->user);
  g_free (self->code);
  g_free (self->fingerprint);
  g_free (self->wanted_display);
  g_free (self->session_id);
  g_free (self->offered_fingerprint);
  g_strfreev (self->displays);
  g_free (self->display);
  g_free (self->codec);
  g_mutex_clear (&self->lock);
  G_OBJECT_CLASS (porthole_stream_session_parent_class)->finalize (object);
}

static void
porthole_stream_session_class_init (PortholeStreamSessionClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = porthole_stream_session_finalize;
  PORTHOLE_SESSION_CLASS (klass)->run = porthole_stream_session_run;
  PORTHOLE_SESSION_CLASS (klass)->interrupt = porthole_stream_session_interrupt;
}

static void
porthole_stream_session_init (PortholeStreamSession *self)
{
  g_mutex_init (&self->lock);
  self->context = g_main_context_new ();
  self->cancellable = g_cancellable_new ();
}

/* The sink is made here, on the main thread, because it makes GTK objects */
static void
build_pipeline (PortholeStreamSession *self)
{
  GstElement *sink, *glsink;
  g_autoptr (GstPad) pad = NULL;
  g_autoptr (GObject) gl_context = NULL;

  self->pipeline = gst_object_ref_sink (gst_pipeline_new (NULL));
  self->webrtc = gst_element_factory_make ("webrtcbin", NULL);
  sink = gst_element_factory_make ("gtk4paintablesink", NULL);
  if (self->webrtc == NULL || sink == NULL)
    {
      self->webrtc = NULL;
      return;
    }
  g_object_set (self->webrtc, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, "latency", 0, NULL);
  {
    g_autoptr (GObject) ice = NULL, agent = NULL;

    /* Never ask a router to open a port to this computer */
    g_object_get (self->webrtc, "ice-agent", &ice, NULL);
    if (ice != NULL)
      g_object_get (ice, "agent", &agent, NULL);
    if (agent != NULL)
      g_object_set (agent, "upnp", FALSE, NULL);
  }
  g_object_get (sink, "paintable", &self->paintable, NULL);
  g_object_set (sink, "sync", FALSE, NULL);

  g_object_get (self->paintable, "gl-context", &gl_context, NULL);
  /* glsinkbin turns everything into 8 bit RGB, so an HDR screen is given the decoder's picture itself */
  glsink = gl_context != NULL && !self->hdr ? gst_element_factory_make ("glsinkbin", NULL) : NULL;
  if (glsink != NULL)
    {
      g_object_set (glsink, "sink", sink, "sync", FALSE, NULL);
      self->video_in = glsink;
    }
  else if (self->hdr)
    {
      self->video_in = sink;
    }
  else
    {
      self->video_in = gst_parse_bin_from_description ("videoconvert name=convert", FALSE, NULL);
      {
        g_autoptr (GstElement) convert = gst_bin_get_by_name (GST_BIN (self->video_in), "convert");
        g_autoptr (GstPad) in = gst_element_get_static_pad (convert, "sink");

        gst_bin_add (GST_BIN (self->video_in), sink);
        gst_element_link (convert, sink);
        gst_element_add_pad (self->video_in, gst_ghost_pad_new ("sink", in));
      }
    }
  gst_bin_add_many (GST_BIN (self->pipeline), self->webrtc, self->video_in, NULL);

  pad = gst_element_get_static_pad (self->video_in, "sink");
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, on_video, self, NULL);
  g_signal_connect (self->webrtc, "pad-added", G_CALLBACK (on_incoming_pad), self);
  g_signal_connect (self->webrtc, "notify::connection-state", G_CALLBACK (on_connection_state), self);
}

PortholeStreamSession *
porthole_stream_session_new (const char *host, int port, const char *socket, const char *user, const char *code,
                             const char *fingerprint, const char *display, int fps, int width, int height,
                             double scale, gboolean hdr)
{
  PortholeStreamSession *self;

  gst_init (NULL, NULL);
  self = g_object_new (PORTHOLE_TYPE_STREAM_SESSION, NULL);
  if (socket != NULL)
    self->base = g_strdup ("http://paired");
  else
    self->base = strchr (host, ':') != NULL ? g_strdup_printf ("https://[%s]:%d", host, port)
                                             : g_strdup_printf ("https://%s:%d", host, port);
  self->socket = g_strdup (socket);
  self->user = g_strdup (user);
  self->code = g_strdup (code);
  self->fingerprint = g_strdup (fingerprint);
  self->wanted_display = g_strdup (display);
  self->fps = fps;
  self->width = width & ~1;
  self->height = height & ~1;
  self->scale = scale;
  self->hdr = hdr;
  build_pipeline (self);
  return self;
}
