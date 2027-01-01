/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * RDP, with FreeRDP 3: the graphics pipeline, sound, text clipboard and a desktop that follows the window's size.
 */
#include "porthole-rdp.h"

#include <string.h>

#include <freerdp/channels/channels.h>
#include <freerdp/client.h>
#include <freerdp/client/channels.h>
#include <freerdp/client/cliprdr.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/client/disp.h>
#include <freerdp/codec/h264.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <winpr/input.h>
#include <winpr/synch.h>
#include <winpr/user.h>

struct _PortholeRdpSession
{
  PortholeSession parent_instance;

  char *host;
  int port;
  char *user;
  char *domain;
  char *password;
  char *fingerprint;
  int width, height;

  GMutex context_lock;
  rdpContext *context;

  /* Only on the session's thread */
  char *offered_fingerprint;
  DispClientContext *display;
  CliprdrClientContext *clipboard;
  char *local_text;
  guint buttons;
  int pointer_x, pointer_y;
  int wanted_width, wanted_height;
};

G_DEFINE_FINAL_TYPE (PortholeRdpSession, porthole_rdp_session, PORTHOLE_TYPE_SESSION)

typedef struct
{
  rdpClientContext common;
  PortholeRdpSession *self;
} Context;

#define SELF(context) (((Context *) (context))->self)

/* Clipboard: text only */

static UINT
send_format_list (PortholeRdpSession *self)
{
  CLIPRDR_FORMAT format = { .formatId = CF_UNICODETEXT };
  CLIPRDR_FORMAT_LIST list = { 0 };

  if (self->clipboard == NULL)
    return CHANNEL_RC_OK;
  list.common.msgType = CB_FORMAT_LIST;
  list.numFormats = self->local_text != NULL ? 1 : 0;
  list.formats = &format;
  return self->clipboard->ClientFormatList (self->clipboard, &list);
}

static UINT
on_monitor_ready (CliprdrClientContext *clipboard, const CLIPRDR_MONITOR_READY *ready)
{
  CLIPRDR_GENERAL_CAPABILITY_SET general = {
    .capabilitySetType = CB_CAPSTYPE_GENERAL,
    .capabilitySetLength = 12,
    .version = CB_CAPS_VERSION_2,
    .generalFlags = CB_USE_LONG_FORMAT_NAMES,
  };
  CLIPRDR_CAPABILITIES capabilities = {
    .cCapabilitiesSets = 1,
    .capabilitySets = (CLIPRDR_CAPABILITY_SET *) &general,
  };
  UINT result = clipboard->ClientCapabilities (clipboard, &capabilities);

  return result != CHANNEL_RC_OK ? result : send_format_list (clipboard->custom);
}

static UINT
on_server_format_list (CliprdrClientContext *clipboard, const CLIPRDR_FORMAT_LIST *list)
{
  CLIPRDR_FORMAT_LIST_RESPONSE response = { 0 };
  gboolean text = FALSE;
  UINT result;

  for (UINT32 i = 0; i < list->numFormats; i++)
    text = text || list->formats[i].formatId == CF_UNICODETEXT;

  response.common.msgType = CB_FORMAT_LIST_RESPONSE;
  response.common.msgFlags = CB_RESPONSE_OK;
  result = clipboard->ClientFormatListResponse (clipboard, &response);
  if (result == CHANNEL_RC_OK && text)
    {
      CLIPRDR_FORMAT_DATA_REQUEST request = { .requestedFormatId = CF_UNICODETEXT };

      request.common.msgType = CB_FORMAT_DATA_REQUEST;
      result = clipboard->ClientFormatDataRequest (clipboard, &request);
    }
  return result;
}

static UINT
on_server_format_data_request (CliprdrClientContext *clipboard, const CLIPRDR_FORMAT_DATA_REQUEST *request)
{
  PortholeRdpSession *self = clipboard->custom;
  CLIPRDR_FORMAT_DATA_RESPONSE response = { 0 };
  g_autofree gunichar2 *wide = NULL;
  glong length = 0;

  if (request->requestedFormatId == CF_UNICODETEXT && self->local_text != NULL)
    {
      /* Windows wants CR LF */
      g_auto (GStrv) lines = g_strsplit (self->local_text, "\n", -1);
      g_autofree char *text = g_strjoinv ("\r\n", lines);

      wide = g_utf8_to_utf16 (text, -1, NULL, &length, NULL);
    }

  response.common.msgType = CB_FORMAT_DATA_RESPONSE;
  response.common.msgFlags = wide != NULL ? CB_RESPONSE_OK : CB_RESPONSE_FAIL;
  response.common.dataLen = wide != NULL ? (length + 1) * 2 : 0;
  response.requestedFormatData = (const BYTE *) wide;
  return clipboard->ClientFormatDataResponse (clipboard, &response);
}

static UINT
on_server_format_data_response (CliprdrClientContext *clipboard, const CLIPRDR_FORMAT_DATA_RESPONSE *response)
{
  gsize units = response->common.dataLen / 2;
  g_autofree gunichar2 *wide = NULL;
  g_autofree char *text = NULL;

  if ((response->common.msgFlags & CB_RESPONSE_OK) == 0 || units == 0 || response->requestedFormatData == NULL)
    return CHANNEL_RC_OK;

  wide = g_new0 (gunichar2, units + 1);
  memcpy (wide, response->requestedFormatData, units * 2);
  text = g_utf16_to_utf8 (wide, -1, NULL, NULL, NULL);
  if (text != NULL)
    {
      g_auto (GStrv) lines = g_strsplit (text, "\r\n", -1);
      g_autofree char *unix_text = g_strjoinv ("\n", lines);

      porthole_session_emit_clipboard (PORTHOLE_SESSION (clipboard->custom), unix_text);
    }
  return CHANNEL_RC_OK;
}

static void
on_channel_connected (void *data, const ChannelConnectedEventArgs *e)
{
  rdpContext *context = data;
  PortholeRdpSession *self = SELF (context);

  if (strcmp (e->name, DISP_DVC_CHANNEL_NAME) == 0)
    {
      self->display = (DispClientContext *) e->pInterface;
    }
  else if (strcmp (e->name, CLIPRDR_SVC_CHANNEL_NAME) == 0)
    {
      self->clipboard = (CliprdrClientContext *) e->pInterface;
      self->clipboard->custom = self;
      self->clipboard->MonitorReady = on_monitor_ready;
      self->clipboard->ServerFormatList = on_server_format_list;
      self->clipboard->ServerFormatDataRequest = on_server_format_data_request;
      self->clipboard->ServerFormatDataResponse = on_server_format_data_response;
    }
  else
    {
      freerdp_client_OnChannelConnectedEventHandler (data, e);
    }
}

static void
on_channel_disconnected (void *data, const ChannelDisconnectedEventArgs *e)
{
  rdpContext *context = data;
  PortholeRdpSession *self = SELF (context);

  if (strcmp (e->name, DISP_DVC_CHANNEL_NAME) == 0)
    self->display = NULL;
  else if (strcmp (e->name, CLIPRDR_SVC_CHANNEL_NAME) == 0)
    self->clipboard = NULL;
  else
    freerdp_client_OnChannelDisconnectedEventHandler (data, e);
}

/* The picture */

static BOOL
on_end_paint (rdpContext *context)
{
  rdpGdi *gdi = context->gdi;
  GDI_RGN *invalid;

  if (gdi == NULL || gdi->primary == NULL || gdi->primary_buffer == NULL)
    return TRUE;
  invalid = gdi->primary->hdc->hwnd->invalid;
  if (invalid->null)
    return TRUE;
  porthole_session_update (PORTHOLE_SESSION (SELF (context)), gdi->primary_buffer, gdi->width, gdi->height,
                           gdi->stride, invalid->x, invalid->y, invalid->w, invalid->h);
  return TRUE;
}

static BOOL
on_desktop_resize (rdpContext *context)
{
  return gdi_resize (context->gdi,
                     freerdp_settings_get_uint32 (context->settings, FreeRDP_DesktopWidth),
                     freerdp_settings_get_uint32 (context->settings, FreeRDP_DesktopHeight));
}

static BOOL
pre_connect (freerdp *instance)
{
  wPubSub *pub_sub = instance->context->pubSub;

  if (PubSub_SubscribeChannelConnected (pub_sub, on_channel_connected) != CHANNEL_RC_OK ||
      PubSub_SubscribeChannelDisconnected (pub_sub, on_channel_disconnected) != CHANNEL_RC_OK)
    return FALSE;
  return freerdp_client_load_addins (instance->context->channels, instance->context->settings);
}

static BOOL
post_connect (freerdp *instance)
{
  if (!gdi_init (instance, PIXEL_FORMAT_BGRX32))
    return FALSE;
  instance->context->update->EndPaint = on_end_paint;
  instance->context->update->DesktopResize = on_desktop_resize;
  return TRUE;
}

static void
post_disconnect (freerdp *instance)
{
  gdi_free (instance);
}

/* A certificate nobody has accepted yet: note it, and refuse. The app asks the person and connects again. */
static DWORD
verify_certificate (freerdp *instance, const char *host, UINT16 port, const char *common_name, const char *subject,
                    const char *issuer, const char *fingerprint, DWORD flags)
{
  PortholeRdpSession *self = SELF (instance->context);

  g_free (self->offered_fingerprint);
  self->offered_fingerprint = g_strdup (fingerprint);
  return 0;
}

static DWORD
verify_changed_certificate (freerdp *instance, const char *host, UINT16 port, const char *common_name,
                            const char *subject, const char *issuer, const char *fingerprint,
                            const char *old_subject, const char *old_issuer, const char *old_fingerprint,
                            DWORD flags)
{
  return verify_certificate (instance, host, port, common_name, subject, issuer, fingerprint, flags);
}

static BOOL
client_new (freerdp *instance, rdpContext *context)
{
  instance->PreConnect = pre_connect;
  instance->PostConnect = post_connect;
  instance->PostDisconnect = post_disconnect;
  instance->VerifyCertificateEx = verify_certificate;
  instance->VerifyChangedCertificateEx = verify_changed_certificate;
  return TRUE;
}

static int
client_entry (RDP_CLIENT_ENTRY_POINTS *points)
{
  points->Version = RDP_CLIENT_INTERFACE_VERSION;
  points->Size = sizeof (RDP_CLIENT_ENTRY_POINTS_V1);
  points->ContextSize = sizeof (Context);
  points->ClientNew = client_new;
  return 0;
}

static gboolean
have_h264 (void)
{
  H264_CONTEXT *h264 = h264_context_new (FALSE);
  gboolean works = h264 != NULL && h264_context_reset (h264, 640, 480);

  h264_context_free (h264);
  return works;
}

static gboolean
configure (PortholeRdpSession *self, rdpSettings *s)
{
  gboolean h264 = have_h264 ();
  gboolean ok = freerdp_settings_set_string (s, FreeRDP_ServerHostname, self->host)
    && freerdp_settings_set_uint32 (s, FreeRDP_ServerPort, self->port)
    && freerdp_settings_set_string (s, FreeRDP_Username, self->user != NULL ? self->user : "")
    && freerdp_settings_set_string (s, FreeRDP_Password, self->password != NULL ? self->password : "")
    && freerdp_settings_set_bool (s, FreeRDP_IgnoreCertificate, FALSE)
    && freerdp_settings_set_bool (s, FreeRDP_AutoAcceptCertificate, FALSE)
    && freerdp_settings_set_uint32 (s, FreeRDP_DesktopWidth, self->width)
    && freerdp_settings_set_uint32 (s, FreeRDP_DesktopHeight, self->height)
    && freerdp_settings_set_uint32 (s, FreeRDP_ColorDepth, 32)
    && freerdp_settings_set_uint32 (s, FreeRDP_ConnectionType, CONNECTION_TYPE_LAN)
    && freerdp_settings_set_bool (s, FreeRDP_NetworkAutoDetect, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_SupportGraphicsPipeline, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_GfxH264, h264)
    && freerdp_settings_set_bool (s, FreeRDP_GfxAVC444, h264)
    && freerdp_settings_set_bool (s, FreeRDP_GfxAVC444v2, h264)
    && freerdp_settings_set_bool (s, FreeRDP_GfxProgressive, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_RemoteFxCodec, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_DynamicResolutionUpdate, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_SupportDisplayControl, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_AudioPlayback, TRUE)
    && freerdp_settings_set_bool (s, FreeRDP_RedirectClipboard, TRUE);

  if (ok && self->domain != NULL && self->domain[0] != '\0')
    ok = freerdp_settings_set_string (s, FreeRDP_Domain, self->domain);
  if (ok && self->fingerprint != NULL && self->fingerprint[0] != '\0')
    {
      /* FreeRDP wants each one named with its hash, and tells us the SHA-256 one */
      g_autofree char *accepted = g_strconcat ("sha256:", self->fingerprint, NULL);

      ok = freerdp_settings_set_string (s, FreeRDP_CertificateAcceptedFingerprints, accepted);
    }
  return ok;
}

/* Input */

static void
send_buttons (PortholeRdpSession *self, rdpInput *input, guint buttons, int x, int y)
{
  static const UINT16 flags[] = { PTR_FLAGS_BUTTON1, PTR_FLAGS_BUTTON3, PTR_FLAGS_BUTTON2 };
  static const UINT16 extended[] = { PTR_XFLAGS_BUTTON1, PTR_XFLAGS_BUTTON2 };
  guint changed = buttons ^ self->buttons;

  if (x != self->pointer_x || y != self->pointer_y)
    freerdp_input_send_mouse_event (input, PTR_FLAGS_MOVE, x, y);

  for (int i = 0; i < 3; i++)
    if (changed & (1 << i))
      freerdp_input_send_mouse_event (input, flags[i] | ((buttons & (1 << i)) ? PTR_FLAGS_DOWN : 0), x, y);
  for (int i = 0; i < 2; i++)
    if (changed & (8 << i))
      freerdp_input_send_extended_mouse_event (input,
                                               extended[i] | ((buttons & (8 << i)) ? PTR_XFLAGS_DOWN : 0), x, y);

  self->buttons = buttons;
  self->pointer_x = x;
  self->pointer_y = y;
}

static void
send_wheel (rdpInput *input, UINT16 kind, int units, int x, int y)
{
  /* Nine bits of two's complement */
  units = CLAMP (units, -255, 255);
  if (units != 0)
    freerdp_input_send_mouse_event (input, kind | (units < 0 ? PTR_FLAGS_WHEEL_NEGATIVE : 0) | (units & 0xFF), x, y);
}

static void
send_text (rdpInput *input, const char *text)
{
  glong length = 0;
  g_autofree gunichar2 *wide = g_utf8_to_utf16 (text, -1, NULL, &length, NULL);

  for (glong i = 0; i < length; i++)
    {
      freerdp_input_send_unicode_keyboard_event (input, 0, wide[i] == '\n' ? '\r' : wide[i]);
      freerdp_input_send_unicode_keyboard_event (input, KBD_FLAGS_RELEASE, wide[i] == '\n' ? '\r' : wide[i]);
    }
}

static void
apply_size (PortholeRdpSession *self)
{
  DISPLAY_CONTROL_MONITOR_LAYOUT layout = {
    .Flags = DISPLAY_CONTROL_MONITOR_PRIMARY,
    .Width = CLAMP (self->wanted_width, 200, 8192) & ~1,
    .Height = CLAMP (self->wanted_height, 200, 8192),
    .Orientation = ORIENTATION_LANDSCAPE,
    .DesktopScaleFactor = 100,
    .DeviceScaleFactor = 100,
  };

  /* Asked for again once the channel is there */
  if (self->display == NULL || self->display->SendMonitorLayout == NULL || self->wanted_width == 0)
    return;
  self->display->SendMonitorLayout (self->display, 1, &layout);
  self->wanted_width = self->wanted_height = 0;
}

static void
perform (PortholeRdpSession *self, rdpContext *context, PortholeCommand *command)
{
  rdpInput *input = context->input;

  switch (command->type)
    {
    case PORTHOLE_COMMAND_POINTER:
      send_buttons (self, input, command->buttons, command->x, command->y);
      break;

    case PORTHOLE_COMMAND_SCROLL:
      send_wheel (input, PTR_FLAGS_WHEEL, (int) (-command->dy * 120), command->x, command->y);
      send_wheel (input, PTR_FLAGS_HWHEEL, (int) (command->dx * 120), command->x, command->y);
      break;

    case PORTHOLE_COMMAND_KEY:
      {
        DWORD key = GetVirtualKeyCodeFromKeycode (command->keycode, WINPR_KEYCODE_TYPE_XKB);
        DWORD code = GetVirtualScanCodeFromVirtualKeyCode (key, WINPR_KBD_TYPE_IBM_ENHANCED);

        if (code != 0)
          freerdp_input_send_keyboard_event_ex (input, command->pressed, FALSE, code);
        break;
      }

    case PORTHOLE_COMMAND_TEXT:
      send_text (input, command->text);
      break;

    case PORTHOLE_COMMAND_CLIPBOARD:
      g_free (self->local_text);
      self->local_text = g_steal_pointer (&command->text);
      send_format_list (self);
      break;

    case PORTHOLE_COMMAND_RESIZE:
      self->wanted_width = command->x;
      self->wanted_height = command->y;
      break;
    }
}

static void
report_failure (PortholeRdpSession *self, rdpContext *context)
{
  PortholeSession *session = PORTHOLE_SESSION (self);
  UINT32 code = freerdp_get_last_error (context);

  if (self->offered_fingerprint != NULL)
    {
      porthole_session_emit_ended (session, PORTHOLE_END_CERTIFICATE, self->offered_fingerprint);
      return;
    }
  switch (code)
    {
    case FREERDP_ERROR_AUTHENTICATION_FAILED:
    case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
    case FREERDP_ERROR_CONNECT_WRONG_PASSWORD:
    case FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS:
    case FREERDP_ERROR_CONNECT_PASSWORD_EXPIRED:
      porthole_session_emit_ended (session, PORTHOLE_END_PASSWORD, freerdp_get_last_error_string (code));
      break;
    default:
      porthole_session_emit_ended (session, PORTHOLE_END_FAILED, freerdp_get_last_error_string (code));
      break;
    }
}

static void
porthole_rdp_session_run (PortholeSession *session)
{
  PortholeRdpSession *self = PORTHOLE_RDP_SESSION (session);
  RDP_CLIENT_ENTRY_POINTS points = { 0 };
  rdpContext *context;
  HANDLE wake;
  PortholeCommand *command;

  client_entry (&points);
  context = freerdp_client_context_new (&points);
  if (context == NULL || !configure (self, context->settings))
    {
      porthole_session_emit_ended (session, PORTHOLE_END_FAILED, "");
      if (context != NULL)
        freerdp_client_context_free (context);
      return;
    }
  SELF (context) = self;

  g_mutex_lock (&self->context_lock);
  self->context = context;
  g_mutex_unlock (&self->context_lock);

  wake = CreateFileDescriptorEvent (NULL, FALSE, FALSE, porthole_session_wake_fd (session), WINPR_FD_READ);

  if (porthole_session_quitting (session) || !freerdp_connect (context->instance))
    {
      report_failure (self, context);
    }
  else
    {
      porthole_session_emit_connected (session);
      while (!porthole_session_quitting (session) && !freerdp_shall_disconnect_context (context))
        {
          HANDLE handles[MAXIMUM_WAIT_OBJECTS];
          DWORD count = freerdp_get_event_handles (context, handles, ARRAYSIZE (handles) - 1);

          if (count == 0)
            break;
          handles[count++] = wake;
          if (WaitForMultipleObjects (count, handles, FALSE, 200) == WAIT_FAILED)
            break;
          while ((command = porthole_session_next_command (session)) != NULL)
            {
              perform (self, context, command);
              porthole_command_free (command);
            }
          apply_size (self);
          if (!freerdp_check_event_handles (context))
            break;
        }
      porthole_session_emit_ended (session, PORTHOLE_END_CLOSED,
                                   freerdp_get_last_error_string (freerdp_get_last_error (context)));
      freerdp_disconnect (context->instance);
    }

  g_mutex_lock (&self->context_lock);
  self->context = NULL;
  g_mutex_unlock (&self->context_lock);

  if (wake != NULL)
    CloseHandle (wake);
  freerdp_client_context_free (context);
}

static void
porthole_rdp_session_interrupt (PortholeSession *session)
{
  PortholeRdpSession *self = PORTHOLE_RDP_SESSION (session);

  g_mutex_lock (&self->context_lock);
  if (self->context != NULL)
    freerdp_abort_connect_context (self->context);
  g_mutex_unlock (&self->context_lock);
}

static void
porthole_rdp_session_finalize (GObject *object)
{
  PortholeRdpSession *self = PORTHOLE_RDP_SESSION (object);

  g_free (self->host);
  g_free (self->user);
  g_free (self->domain);
  g_free (self->password);
  g_free (self->fingerprint);
  g_free (self->offered_fingerprint);
  g_free (self->local_text);
  g_mutex_clear (&self->context_lock);
  G_OBJECT_CLASS (porthole_rdp_session_parent_class)->finalize (object);
}

static void
porthole_rdp_session_class_init (PortholeRdpSessionClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = porthole_rdp_session_finalize;
  PORTHOLE_SESSION_CLASS (klass)->run = porthole_rdp_session_run;
  PORTHOLE_SESSION_CLASS (klass)->interrupt = porthole_rdp_session_interrupt;
}

static void
porthole_rdp_session_init (PortholeRdpSession *self)
{
  g_mutex_init (&self->context_lock);
}

PortholeRdpSession *
porthole_rdp_session_new (const char *host, int port, const char *user, const char *domain, const char *password,
                          const char *fingerprint, int width, int height)
{
  PortholeRdpSession *self = g_object_new (PORTHOLE_TYPE_RDP_SESSION, NULL);

  self->host = g_strdup (host);
  self->port = port;
  self->user = g_strdup (user);
  self->domain = g_strdup (domain);
  self->password = g_strdup (password);
  self->fingerprint = g_strdup (fingerprint);
  self->width = width;
  self->height = height;
  return self;
}
