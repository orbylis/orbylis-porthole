/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * GTK does not say whether a monitor shows HDR, so the compositor is asked, over Wayland's colour management protocol.
 */

#include "porthole-hdr.h"

#include <gdk/wayland/gdkwayland.h>

#include "color-management-v1-client-protocol.h"

typedef struct
{
  struct wp_color_manager_v1 *manager;
  gboolean done, ready, pq;
} Asked;

static void
on_global (void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
  Asked *asked = data;

  if (g_str_equal (interface, wp_color_manager_v1_interface.name) && asked->manager == NULL)
    asked->manager = wl_registry_bind (registry, name, &wp_color_manager_v1_interface, 1);
}

static void
on_global_remove (void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { on_global, on_global_remove };

static void
on_failed (void *data, struct wp_image_description_v1 *description, uint32_t cause, const char *message)
{
  ((Asked *) data)->done = TRUE;
}

static void
on_ready (void *data, struct wp_image_description_v1 *description, uint32_t identity)
{
  Asked *asked = data;

  asked->done = asked->ready = TRUE;
}

static const struct wp_image_description_v1_listener description_listener = {
  .failed = on_failed,
  .ready = on_ready,
};

static void
on_done (void *data, struct wp_image_description_info_v1 *info)
{
  ((Asked *) data)->done = TRUE;
}

static void
on_icc_file (void *data, struct wp_image_description_info_v1 *info, int32_t icc, uint32_t size)
{
  close (icc);
}

static void
on_primaries (void *data, struct wp_image_description_info_v1 *info, int32_t r_x, int32_t r_y, int32_t g_x,
              int32_t g_y, int32_t b_x, int32_t b_y, int32_t w_x, int32_t w_y)
{
}

static void
on_named (void *data, struct wp_image_description_info_v1 *info, uint32_t value)
{
}

static void
on_tf_named (void *data, struct wp_image_description_info_v1 *info, uint32_t tf)
{
  if (tf == WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ)
    ((Asked *) data)->pq = TRUE;
}

static void
on_luminances (void *data, struct wp_image_description_info_v1 *info, uint32_t min, uint32_t max, uint32_t reference)
{
}

static void
on_target_luminance (void *data, struct wp_image_description_info_v1 *info, uint32_t min, uint32_t max)
{
}

static const struct wp_image_description_info_v1_listener info_listener = {
  .done = on_done,
  .icc_file = on_icc_file,
  .primaries = on_primaries,
  .primaries_named = on_named,
  .tf_power = on_named,
  .tf_named = on_tf_named,
  .luminances = on_luminances,
  .target_primaries = on_primaries,
  .target_luminance = on_target_luminance,
  .target_max_cll = on_named,
  .target_max_fall = on_named,
};

gboolean
porthole_monitor_is_hdr (GdkMonitor *monitor)
{
  Asked asked = { 0 };
  struct wl_display *display, *wrapper;
  struct wl_event_queue *queue;
  struct wl_registry *registry;
  struct wp_color_management_output_v1 *output = NULL;
  struct wp_image_description_v1 *description = NULL;
  struct wp_image_description_info_v1 *info = NULL;

  if (monitor == NULL || !GDK_IS_WAYLAND_MONITOR (monitor))
    return FALSE;
  display = gdk_wayland_display_get_wl_display (gdk_monitor_get_display (monitor));

  /* A queue of our own, so that nothing of GTK's is dispatched while waiting */
  queue = wl_display_create_queue (display);
  wrapper = wl_proxy_create_wrapper (display);
  wl_proxy_set_queue ((struct wl_proxy *) wrapper, queue);
  registry = wl_display_get_registry (wrapper);
  wl_proxy_wrapper_destroy (wrapper);
  wl_registry_add_listener (registry, &registry_listener, &asked);
  if (wl_display_roundtrip_queue (display, queue) < 0 || asked.manager == NULL)
    goto out;

  output = wp_color_manager_v1_get_output (asked.manager, gdk_wayland_monitor_get_wl_output (monitor));
  description = wp_color_management_output_v1_get_image_description (output);
  wp_image_description_v1_add_listener (description, &description_listener, &asked);
  while (!asked.done)
    if (wl_display_roundtrip_queue (display, queue) < 0)
      goto out;
  if (!asked.ready)
    goto out;

  asked.done = FALSE;
  info = wp_image_description_v1_get_information (description);
  wp_image_description_info_v1_add_listener (info, &info_listener, &asked);
  while (!asked.done)
    if (wl_display_roundtrip_queue (display, queue) < 0)
      goto out;

out:
  if (info != NULL)
    wp_image_description_info_v1_destroy (info);
  if (description != NULL)
    wp_image_description_v1_destroy (description);
  if (output != NULL)
    wp_color_management_output_v1_destroy (output);
  if (asked.manager != NULL)
    wp_color_manager_v1_destroy (asked.manager);
  wl_registry_destroy (registry);
  wl_event_queue_destroy (queue);
  return asked.pq;
}
