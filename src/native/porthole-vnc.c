/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * VNC, with libvncclient.
 */
#include "porthole-vnc.h"

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>

#include <rfb/rfbclient.h>

struct _PortholeVncSession
{
  PortholeSession parent_instance;

  char *host;
  int port;
  char *user;
  char *password;

  /* Only on the session's thread */
  gboolean asked_for_password;
  guint8 *framebuffer;
  int left, top, right, bottom;
  guint buttons;
};

G_DEFINE_FINAL_TYPE (PortholeVncSession, porthole_vnc_session, PORTHOLE_TYPE_SESSION)

static int tag;

static PortholeVncSession *
session_of (rfbClient *client)
{
  return rfbClientGetClientData (client, &tag);
}

static char *
get_password (rfbClient *client)
{
  PortholeVncSession *self = session_of (client);

  self->asked_for_password = TRUE;
  /* libvncclient frees it */
  return self->password != NULL ? strdup (self->password) : NULL;
}

static rfbCredential *
get_credential (rfbClient *client, int type)
{
  PortholeVncSession *self = session_of (client);
  rfbCredential *credential;

  if (type != rfbCredentialTypeUser)
    return NULL;

  self->asked_for_password = TRUE;
  if (self->user == NULL || self->user[0] == '\0' || self->password == NULL)
    return NULL;

  credential = calloc (1, sizeof *credential);
  credential->userCredential.username = strdup (self->user);
  credential->userCredential.password = strdup (self->password);
  return credential;
}

static rfbBool
malloc_framebuffer (rfbClient *client)
{
  PortholeVncSession *self = session_of (client);
  guint64 size = (guint64) client->width * client->height * 4;

  if (client->width <= 0 || client->height <= 0 || client->width > 16384 || client->height > 16384)
    return FALSE;

  g_free (self->framebuffer);
  self->framebuffer = g_try_malloc0 (size);
  client->frameBuffer = self->framebuffer;
  self->left = self->top = 0;
  self->right = client->width;
  self->bottom = client->height;
  client->updateRect.x = client->updateRect.y = 0;
  client->updateRect.w = client->width;
  client->updateRect.h = client->height;
  return self->framebuffer != NULL;
}

static void
got_update (rfbClient *client, int x, int y, int w, int h)
{
  PortholeVncSession *self = session_of (client);

  if (self->right <= self->left)
    {
      self->left = x;
      self->top = y;
      self->right = x + w;
      self->bottom = y + h;
    }
  else
    {
      self->left = MIN (self->left, x);
      self->top = MIN (self->top, y);
      self->right = MAX (self->right, x + w);
      self->bottom = MAX (self->bottom, y + h);
    }
}

static void
finished_update (rfbClient *client)
{
  PortholeVncSession *self = session_of (client);

  if (self->right > self->left)
    porthole_session_update (PORTHOLE_SESSION (self), self->framebuffer, client->width, client->height,
                             client->width * 4, self->left, self->top, self->right - self->left,
                             self->bottom - self->top);
  self->left = self->top = self->right = self->bottom = 0;
}

static void
got_cut_text_utf8 (rfbClient *client, const char *text, int length)
{
  g_autofree char *copy = g_strndup (text, length);

  if (g_utf8_validate (copy, -1, NULL))
    porthole_session_emit_clipboard (PORTHOLE_SESSION (session_of (client)), copy);
}

static void
got_cut_text (rfbClient *client, const char *text, int length)
{
  g_autofree char *utf8 = g_convert (text, length, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);

  if (utf8 != NULL)
    porthole_session_emit_clipboard (PORTHOLE_SESSION (session_of (client)), utf8);
}

static guint
rfb_buttons (guint buttons)
{
  guint mask = buttons & 0x7;

  /* back and forward are buttons 8 and 9 */
  if (buttons & 0x8)
    mask |= 0x80;
  return mask;
}

static void
click_wheel (rfbClient *client, PortholeCommand *command, guint held, guint wheel, int steps)
{
  for (int i = 0; i < steps; i++)
    {
      SendPointerEvent (client, command->x, command->y, held | wheel);
      SendPointerEvent (client, command->x, command->y, held);
    }
}

static void
perform (PortholeVncSession *self, rfbClient *client, PortholeCommand *command)
{
  switch (command->type)
    {
    case PORTHOLE_COMMAND_POINTER:
      self->buttons = rfb_buttons (command->buttons);
      SendPointerEvent (client, command->x, command->y, self->buttons);
      break;

    case PORTHOLE_COMMAND_SCROLL:
      click_wheel (client, command, self->buttons, command->dy < 0 ? rfbButton4Mask : rfbButton5Mask,
                   (int) MIN (ABS (command->dy), 10));
      click_wheel (client, command, self->buttons, command->dx < 0 ? 0x20 : 0x40,
                   (int) MIN (ABS (command->dx), 10));
      break;

    case PORTHOLE_COMMAND_KEY:
      SendKeyEvent (client, command->keyval, command->pressed);
      break;

    case PORTHOLE_COMMAND_TEXT:
      for (const char *p = command->text; *p != '\0'; p = g_utf8_next_char (p))
        {
          gunichar c = g_utf8_get_char (p);
          /* X keysyms: Latin-1 as it is, the rest of Unicode offset */
          guint keysym = c == '\n' ? 0xff0d : c == '\t' ? 0xff09 : c < 0x100 ? c : 0x01000000 | c;

          SendKeyEvent (client, keysym, TRUE);
          SendKeyEvent (client, keysym, FALSE);
        }
      break;

    case PORTHOLE_COMMAND_CLIPBOARD:
      {
        int length = strlen (command->text);

        if (!SendClientCutTextUTF8 (client, command->text, length))
          {
            g_autofree char *latin = g_convert_with_fallback (command->text, length, "ISO-8859-1", "UTF-8", "?",
                                                              NULL, NULL, NULL);
            if (latin != NULL)
              SendClientCutText (client, latin, strlen (latin));
          }
        break;
      }

    case PORTHOLE_COMMAND_RESIZE:
      /* Refused by the library when the server has not said it can */
      SendExtDesktopSize (client, command->x, command->y);
      break;
    }
}

static void
porthole_vnc_session_run (PortholeSession *session)
{
  PortholeVncSession *self = PORTHOLE_VNC_SESSION (session);
  rfbClient *client = rfbGetClient (8, 3, 4);
  PortholeCommand *command;

  rfbClientSetClientData (client, &tag, self);
  client->format.redShift = 16;
  client->format.greenShift = 8;
  client->format.blueShift = 0;
  client->GetPassword = get_password;
  client->GetCredential = get_credential;
  client->MallocFrameBuffer = malloc_framebuffer;
  client->GotFrameBufferUpdate = got_update;
  client->FinishedFrameBufferUpdate = finished_update;
  client->GotXCutText = got_cut_text;
  client->GotXCutTextUTF8 = got_cut_text_utf8;
  client->canHandleNewFBSize = TRUE;
  client->appData.encodingsString = "tight zrle ultra copyrect hextile zlib corre rre raw";
  client->appData.compressLevel = 3;
  client->appData.qualityLevel = 8;
  client->appData.useRemoteCursor = FALSE;
  client->connectTimeout = 10;
  client->readTimeout = 30;
  client->serverHost = strdup (self->host);
  client->serverPort = self->port;

  /* Frees the client when it fails */
  if (!rfbInitClient (client, NULL, NULL))
    {
      if (self->asked_for_password)
        porthole_session_emit_ended (session, PORTHOLE_END_PASSWORD, "");
      else
        porthole_session_emit_ended (session, PORTHOLE_END_FAILED, "");
      g_clear_pointer (&self->framebuffer, g_free);
      return;
    }

  porthole_session_emit_connected (session);

  while (!porthole_session_quitting (session))
    {
      struct pollfd fds[2] = {
        { .fd = client->sock, .events = POLLIN },
        { .fd = porthole_session_wake_fd (session), .events = POLLIN },
      };

      if (client->buffered == 0 && poll (fds, 2, 200) < 0 && errno != EINTR)
        break;

      while ((command = porthole_session_next_command (session)) != NULL)
        {
          perform (self, client, command);
          porthole_command_free (command);
        }

      if (client->buffered > 0 || (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
        {
          if (!HandleRFBServerMessage (client))
            break;
        }
    }

  porthole_session_emit_ended (session, PORTHOLE_END_CLOSED, "");
  rfbClientCleanup (client);
  g_clear_pointer (&self->framebuffer, g_free);
}

static void
porthole_vnc_session_finalize (GObject *object)
{
  PortholeVncSession *self = PORTHOLE_VNC_SESSION (object);

  g_free (self->host);
  g_free (self->user);
  g_free (self->password);
  G_OBJECT_CLASS (porthole_vnc_session_parent_class)->finalize (object);
}

static void
porthole_vnc_session_class_init (PortholeVncSessionClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = porthole_vnc_session_finalize;
  PORTHOLE_SESSION_CLASS (klass)->run = porthole_vnc_session_run;
}

static void
porthole_vnc_session_init (PortholeVncSession *self)
{
}

PortholeVncSession *
porthole_vnc_session_new (const char *host, int port, const char *user, const char *password)
{
  PortholeVncSession *self = g_object_new (PORTHOLE_TYPE_VNC_SESSION, NULL);

  self->host = g_strdup (host);
  self->port = port;
  self->user = g_strdup (user);
  self->password = g_strdup (password);
  return self;
}
