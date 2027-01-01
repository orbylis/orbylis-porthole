/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2027 Orbylis Desktop
 *
 * The ways out of full screen, over the picture: a word about the keys on the way in, and a bar that comes down when
 * the pointer rests at the top edge.
 */

namespace Porthole {
    public class FullscreenBar : Object {
        /* How long the pointer rests at the top edge before the bar comes down, so reaching past it does not */
        private const uint DWELL_MS = 500;
        private const uint HINT_SECONDS = 4;
        /* This far below the bar, it goes away again */
        private const int SLACK = 24;
        /* The height of an Orbylis computer's panel, which the bar stays under */
        public const int PANEL_HEIGHT = 30;

        public Gtk.Revealer bar { get; private set; }
        public Gtk.Revealer hint { get; private set; }
        public Gtk.MenuButton screens { get; private set; }
        /* Kept on screen until unpinned */
        public Gtk.ToggleButton pin { get; private set; }
        /* How far down the bar hangs: under the other computer's panel, where it has one */
        public int offset { get; set; default = 0; }

        private bool active = false;
        private uint dwell_source = 0;
        private uint hint_source = 0;
        private Gtk.Box box;

        public FullscreenBar (string name) {
            pin = new Gtk.ToggleButton () { icon_name = "view-pin-symbolic", tooltip_text = _("Keep this bar showing") };
            screens = new Gtk.MenuButton () {
                icon_name = "video-display-symbolic", tooltip_text = _("Screen"), visible = false
            };
            var statistics = button ("help-info-symbolic", _("Statistics"), "win.statistics");
            var minimize = button ("window-minimize-symbolic", _("Minimize"), "window.minimize");
            var leave = button ("view-restore-symbolic", _("Leave full screen"), "win.fullscreen");
            var disconnect_button = button ("window-close-symbolic", _("Disconnect"), "win.disconnect");
            disconnect_button.add_css_class (Granite.CssClass.DESTRUCTIVE);

            box = new Gtk.Box (Gtk.Orientation.HORIZONTAL, 3);
            /* The theme's own colours: its button icons cannot be read on the dark on-screen style */
            box.add_css_class (Granite.CssClass.CARD);
            foreach (unowned var child in new Gtk.Widget[] {
                pin,
                new Gtk.Label (name) { margin_start = 6, margin_end = 12 },
                screens, statistics,
                new Gtk.Separator (Gtk.Orientation.VERTICAL) { margin_start = 6, margin_end = 6 },
                minimize, leave, disconnect_button
            }) {
                /* The keyboard stays with the other computer */
                child.focus_on_click = false;
                child.margin_top = child.margin_bottom = 6;
                box.append (child);
            }
            pin.margin_start = disconnect_button.margin_end = 6;

            bar = new Gtk.Revealer () {
                child = box, halign = Gtk.Align.CENTER, valign = Gtk.Align.START, visible = false,
                transition_type = Gtk.RevealerTransitionType.SLIDE_DOWN
            };
            bind_property ("offset", bar, "margin-top", BindingFlags.SYNC_CREATE);
            pin.toggled.connect (() => {
                if (pin.active) {
                    show_bar (true);
                }
            });

            var words = new Gtk.Label (_("Ctrl+Alt+F leaves full screen · Ctrl+Alt+D disconnects · Rest the pointer at the top edge for more"));
            words.add_css_class ("osd");
            words.add_css_class (Granite.CssClass.CARD);
            words.margin_bottom = 24;
            hint = new Gtk.Revealer () {
                child = words, halign = Gtk.Align.CENTER, valign = Gtk.Align.END, visible = false, can_target = false,
                transition_type = Gtk.RevealerTransitionType.CROSSFADE
            };
        }

        private Gtk.Button button (string icon, string tooltip, string action) {
            return new Gtk.Button.from_icon_name (icon) { tooltip_text = tooltip, action_name = action };
        }

        /* Full screen with a picture, or not: nothing of this is seen otherwise */
        public void set_active (bool value) {
            if (value == active) {
                return;
            }
            active = value;
            stop_waiting ();
            if (hint_source != 0) {
                Source.remove (hint_source);
                hint_source = 0;
            }
            bar.visible = hint.visible = active;
            bar.reveal_child = active && pin.active;
            hint.reveal_child = active;
            if (active) {
                hint_source = Timeout.add_seconds (HINT_SECONDS, () => {
                    hint_source = 0;
                    hint.reveal_child = false;
                    return Source.REMOVE;
                });
            }
        }

        /* The pointer is `y` from the top of the picture */
        public void pointer (double y) {
            if (!active) {
                return;
            }
            if (y <= 1) {
                if (dwell_source == 0 && !bar.reveal_child) {
                    dwell_source = Timeout.add (DWELL_MS, () => {
                        dwell_source = 0;
                        show_bar (true);
                        return Source.REMOVE;
                    });
                }
                return;
            }
            /* On the way down to a bar that hangs lower is not leaving it */
            var bottom = offset + box.get_height () + SLACK;
            if (y > bottom && !pin.active && !(screens.popover != null && screens.popover.visible)) {
                show_bar (false);
            }
            if (y > 1) {
                stop_waiting ();
            }
        }

        private void show_bar (bool show) {
            bar.reveal_child = show;
        }

        private void stop_waiting () {
            if (dwell_source != 0) {
                Source.remove (dwell_source);
                dwell_source = 0;
            }
        }

        /* For a connection that is going */
        public void close () {
            set_active (false);
        }
    }
}
