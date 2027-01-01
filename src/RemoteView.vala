/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * The other computer's screen, and the keyboard and mouse that drive it. It does not care which protocol is behind it.
 */

namespace Porthole {
    public class RemoteView : Gtk.Widget {
        private const uint RESIZE_DELAY_MS = 300;

        public Session? session { get; private set; default = null; }

        /* A copy of the picture for RDP and VNC, the video sink's paintable for the video connection */
        private Gdk.Paintable? picture = null;
        private ulong contents_handler = 0;
        private ulong size_handler = 0;
        private uint buttons = 0;
        private double pointer_x = 0;
        private double pointer_y = 0;
        private double scroll_x = 0;
        private double scroll_y = 0;
        /* Keys that are down, so a release sends what the press sent */
        private HashTable<uint, uint> held = new HashTable<uint, uint> (null, null);
        private uint resize_source = 0;
        private string last_clipboard = "";
        private ulong clipboard_handler = 0;

        construct {
            focusable = true;
            hexpand = true;
            vexpand = true;
            overflow = Gtk.Overflow.HIDDEN;

            var keys = new Gtk.EventControllerKey ();
            keys.key_pressed.connect ((keyval, keycode) => {
                if (session == null) {
                    return false;
                }
                held[keycode] = keyval;
                session.key (keyval, keycode, true);
                return true;
            });
            keys.key_released.connect ((keyval, keycode) => release (keycode));
            add_controller (keys);

            var motion = new Gtk.EventControllerMotion ();
            motion.enter.connect ((x, y) => move (x, y));
            motion.motion.connect ((x, y) => move (x, y));
            add_controller (motion);

            var click = new Gtk.GestureClick () { button = 0 };
            click.pressed.connect ((n, x, y) => {
                grab_focus ();
                press (click.get_current_button (), true, x, y);
            });
            click.released.connect ((n, x, y) => press (click.get_current_button (), false, x, y));
            add_controller (click);

            /* A drag that leaves the widget still ends here */
            var drag = new Gtk.GestureDrag () { button = 0 };
            drag.drag_update.connect ((dx, dy) => {
                double x, y;
                drag.get_start_point (out x, out y);
                move (x + dx, y + dy);
            });
            drag.drag_end.connect ((dx, dy) => {
                double x, y;
                drag.get_start_point (out x, out y);
                press (drag.get_current_button (), false, x + dx, y + dy);
            });
            add_controller (drag);
            drag.group (click);

            var scroll = new Gtk.EventControllerScroll (Gtk.EventControllerScrollFlags.BOTH_AXES);
            scroll.scroll.connect ((dx, dy) => {
                if (session == null) {
                    return false;
                }
                var unit = scroll.get_unit () == Gdk.ScrollUnit.SURFACE ? 24.0 : 1.0;
                scroll_x += dx / unit;
                scroll_y += dy / unit;
                var steps_x = Math.trunc (scroll_x);
                var steps_y = Math.trunc (scroll_y);
                if (steps_x != 0 || steps_y != 0) {
                    scroll_x -= steps_x;
                    scroll_y -= steps_y;
                    int x, y;
                    if (to_remote (pointer_x, pointer_y, out x, out y)) {
                        session.scroll (x, y, steps_x, steps_y);
                    }
                }
                return true;
            });
            add_controller (scroll);

            var focus = new Gtk.EventControllerFocus ();
            focus.enter.connect (() => {
                inhibit_shortcuts (true);
                send_clipboard.begin ();
            });
            focus.leave.connect (() => {
                release_all ();
                inhibit_shortcuts (false);
            });
            add_controller (focus);
        }

        public void attach (Session connection) {
            detach ();
            session = connection;
            connection.frame.connect (on_frame);
            connection.clipboard.connect (on_clipboard);
            var stream = connection as StreamSession;
            if (stream != null) {
                picture = stream.get_paintable () as Gdk.Paintable;
                if (picture != null) {
                    contents_handler = picture.invalidate_contents.connect (() => queue_draw ());
                    size_handler = picture.invalidate_size.connect (() => queue_draw ());
                }
            }
            clipboard_handler = get_clipboard ().changed.connect (() => {
                if (has_focus) {
                    send_clipboard.begin ();
                }
            });
        }

        public void detach () {
            if (session == null) {
                return;
            }
            release_all ();
            session.frame.disconnect (on_frame);
            session.clipboard.disconnect (on_clipboard);
            session.close ();
            session = null;
            if (contents_handler != 0) {
                picture.disconnect (contents_handler);
                picture.disconnect (size_handler);
                contents_handler = size_handler = 0;
            }
            picture = null;
            last_clipboard = "";
            if (clipboard_handler != 0) {
                get_clipboard ().disconnect (clipboard_handler);
                clipboard_handler = 0;
            }
            if (resize_source != 0) {
                Source.remove (resize_source);
                resize_source = 0;
            }
            queue_draw ();
        }

        /* The other screen's size, or 0 x 0 before the first picture */
        public void get_remote_size (out int width, out int height) {
            width = picture != null ? picture.get_intrinsic_width () : 0;
            height = picture != null ? picture.get_intrinsic_height () : 0;
        }

        /* The picture as it is now, at the other screen's own size */
        public Gdk.Texture? capture () {
            if (picture == null) {
                return null;
            }
            var texture = picture as Gdk.Texture;
            if (texture != null) {
                return texture;
            }
            var image = picture.get_current_image ();
            int width = image.get_intrinsic_width (), height = image.get_intrinsic_height ();
            if (width <= 0 || height <= 0) {
                return null;
            }
            var snapshot = new Gtk.Snapshot ();
            image.snapshot (snapshot, width, height);
            var node = snapshot.to_node ();
            if (node == null) {
                return null;
            }
            /* Drawn in software, which reads the video's textures wherever they are */
            var renderer = new Gsk.CairoRenderer ();
            try {
                renderer.realize_for_display (get_display ());
            } catch (Error e) {
                warning ("%s", e.message);
                return null;
            }
            texture = renderer.render_texture (node, null);
            renderer.unrealize ();
            return texture;
        }

        private void on_frame () {
            int width, height, stride;
            var bytes = session.snapshot (out width, out height, out stride);
            if (bytes == null) {
                return;
            }
            var builder = new Gdk.MemoryTextureBuilder ();
            builder.set_width (width);
            builder.set_height (height);
            builder.set_stride (stride);
            builder.set_format (Gdk.MemoryFormat.B8G8R8X8);
            builder.set_bytes (bytes);
            picture = builder.build ();
            queue_draw ();
        }

        private void on_clipboard (string text) {
            last_clipboard = text;
            get_clipboard ().set_text (text);
        }

        /* The clipboard goes over when the person turns to the remote screen, not to a computer in the background */
        private async void send_clipboard () {
            if (session == null) {
                return;
            }
            try {
                var text = yield get_clipboard ().read_text_async (null);
                if (text != null && text != last_clipboard && session != null) {
                    last_clipboard = text;
                    session.set_clipboard (text);
                }
            } catch (Error e) {
                debug ("%s", e.message);
            }
        }

        private void release (uint keycode) {
            uint keyval = 0;
            if (session != null && held.lookup_extended (keycode, null, out keyval)) {
                held.remove (keycode);
                session.key (keyval, keycode, false);
            }
        }

        private void release_all () {
            foreach (var keycode in held.get_keys ()) {
                release (keycode);
            }
            if (buttons != 0 && session != null) {
                buttons = 0;
                int x, y;
                if (to_remote (pointer_x, pointer_y, out x, out y)) {
                    session.pointer (x, y, 0);
                }
            }
        }

        private void inhibit_shortcuts (bool inhibit) {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var toplevel = surface as Gdk.Toplevel;
            if (toplevel == null) {
                return;
            }
            if (inhibit) {
                toplevel.inhibit_system_shortcuts (null);
            } else {
                toplevel.restore_system_shortcuts ();
            }
        }

        private Graphene.Rect picture_area () {
            var width = get_width ();
            var height = get_height ();
            var area = Graphene.Rect ();
            int remote_width, remote_height;
            get_remote_size (out remote_width, out remote_height);
            if (remote_width <= 0 || remote_height <= 0 || width == 0 || height == 0) {
                return area;
            }
            var scale = double.min ((double) width / remote_width, (double) height / remote_height);
            var w = (float) (remote_width * scale);
            var h = (float) (remote_height * scale);
            area.init (((float) width - w) / 2, ((float) height - h) / 2, w, h);
            return area;
        }

        private bool to_remote (double x, double y, out int remote_x, out int remote_y) {
            remote_x = remote_y = 0;
            var area = picture_area ();
            if (area.size.width <= 0 || area.size.height <= 0) {
                return false;
            }
            int width, height;
            get_remote_size (out width, out height);
            remote_x = (int) ((x - area.origin.x) / area.size.width * width);
            remote_y = (int) ((y - area.origin.y) / area.size.height * height);
            remote_x = remote_x.clamp (0, width - 1);
            remote_y = remote_y.clamp (0, height - 1);
            return true;
        }

        private void move (double x, double y) {
            pointer_x = x;
            pointer_y = y;
            int remote_x = 0, remote_y = 0;
            if (session != null && to_remote (x, y, out remote_x, out remote_y)) {
                session.pointer (remote_x, remote_y, buttons);
            }
        }

        private void press (uint button, bool down, double x, double y) {
            uint bit;
            switch (button) {
                case Gdk.BUTTON_PRIMARY:
                    bit = 1;
                    break;
                case Gdk.BUTTON_MIDDLE:
                    bit = 2;
                    break;
                case Gdk.BUTTON_SECONDARY:
                    bit = 4;
                    break;
                case 8:
                    bit = 8;
                    break;
                case 9:
                    bit = 16;
                    break;
                default:
                    return;
            }
            buttons = down ? buttons | bit : buttons & ~bit;
            move (x, y);
        }

        protected override void size_allocate (int width, int height, int baseline) {
            if (session == null) {
                return;
            }
            /* Once the window stops changing, ask for a screen of its size in real pixels */
            if (resize_source != 0) {
                Source.remove (resize_source);
            }
            resize_source = Timeout.add (RESIZE_DELAY_MS, () => {
                resize_source = 0;
                if (session != null) {
                    int w, h;
                    get_pixel_size (out w, out h);
                    session.resize (w, h);
                }
                return Source.REMOVE;
            });
        }

        public void get_pixel_size (out int width, out int height) {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var scale = surface != null ? surface.scale : 1.0;
            width = (int) Math.round (get_width () * scale);
            height = (int) Math.round (get_height () * scale);
        }

        protected override void snapshot (Gtk.Snapshot snapshot) {
            var all = Graphene.Rect ();
            all.init (0, 0, get_width (), get_height ());
            snapshot.append_color ({ 0, 0, 0, 1 }, all);
            var area = picture_area ();
            if (area.size.width <= 0) {
                return;
            }
            var texture = picture as Gdk.Texture;
            if (texture != null) {
                /* Sharp pixels when shown at their own size, smooth when scaled */
                snapshot.append_scaled_texture (texture, Gsk.ScalingFilter.TRILINEAR, area);
            } else {
                snapshot.save ();
                snapshot.translate (area.origin);
                picture.snapshot (snapshot, area.size.width, area.size.height);
                snapshot.restore ();
            }
        }
    }
}
