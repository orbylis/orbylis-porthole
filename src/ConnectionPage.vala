/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * One connection: it signs in, asks about an unknown certificate, and shows the screen until either side ends it.
 */

namespace Porthole {
    public class ConnectionPage : Gtk.Box {
        public Device device { get; construct; }
        public Endpoint endpoint { get; construct; }
        public Store store { get; construct; }
        public RemoteView view { get; private set; }
        public FullscreenBar fullscreen_bar { get; private set; }
        private bool full_screen = false;
        public bool connected { get; private set; default = false; }
        /* Why there is no connection yet: "needs_person", "failed" or "" */
        public string blocked { get; private set; default = ""; }
        public string blocked_message { get; private set; default = ""; }

        /* The person is done with this connection */
        public signal void leave ();
        /* The other computer's screens are known: each as "id\tname", and the one shown */
        public signal void screens (string[] displays, string current);

        private Gtk.Stack stack;
        private Granite.Placeholder problem;
        private Gtk.Label waiting;
        private string? password = null;
        private bool remember = false;
        private Login login;
        private string? display = null;
        /* For another Orbylis computer: how to sign in, and the pairing's way there */
        private HostInfo host = new HostInfo ();
        private string? socket = null;
        private Gtk.Label statistics;
        private Gtk.Box agent_banner;
        private uint statistics_source = 0;
        /* The person has left: whatever was still being asked for is dropped */
        private bool closed = false;

        public ConnectionPage (Device device, Endpoint endpoint, Store store) {
            Object (orientation: Gtk.Orientation.VERTICAL, device: device, endpoint: endpoint, store: store);
        }

        construct {
            view = new RemoteView ();

            var spinner = new Gtk.Spinner () { spinning = true, width_request = 32, height_request = 32 };
            waiting = new Gtk.Label (_("Connecting to %s…").printf (device.name));
            var connecting = new Gtk.Box (Gtk.Orientation.VERTICAL, 12) {
                halign = Gtk.Align.CENTER, valign = Gtk.Align.CENTER
            };
            connecting.append (spinner);
            connecting.append (waiting);

            problem = new Granite.Placeholder ("") {
                icon = new ThemedIcon ("network-error")
            };
            var again = problem.append_button (new ThemedIcon ("view-refresh"), _("Try Again"), "");
            again.clicked.connect (() => open.begin ());

            stack = new Gtk.Stack () { hexpand = true, vexpand = true };
            stack.add_named (connecting, "connecting");
            statistics = new Gtk.Label (null) {
                halign = Gtk.Align.START, valign = Gtk.Align.START, margin_start = 12, margin_top = 12,
                visible = false, can_target = false
            };
            statistics.add_css_class ("osd");
            statistics.add_css_class ("monospace");
            var screen = new Gtk.Overlay () { child = view };
            screen.add_overlay (statistics);
            stack.add_named (screen, "screen");
            stack.add_named (problem, "problem");

            var stop = new Gtk.Button.with_label (_("Stop"));
            stop.clicked.connect (() => {
                store.agents = false;
                view.grab_focus ();
            });
            agent_banner = new Gtk.Box (Gtk.Orientation.HORIZONTAL, 12) {
                halign = Gtk.Align.CENTER, valign = Gtk.Align.START, margin_top = 12, visible = false
            };
            agent_banner.add_css_class ("osd");
            agent_banner.add_css_class (Granite.CssClass.CARD);
            agent_banner.append (new Gtk.Label (_("An agent is using this connection")) { margin_start = 12 });
            agent_banner.append (stop);
            store.notify["agents"].connect (on_agents);

            fullscreen_bar = new FullscreenBar (device.name);
            var overlay = new Gtk.Overlay () { child = stack };
            overlay.add_overlay (fullscreen_bar.hint);
            overlay.add_overlay (fullscreen_bar.bar);
            overlay.add_overlay (agent_banner);
            append (overlay);

            /* Seen on the way past: the picture still gets the pointer */
            var pointer = new Gtk.EventControllerMotion () { propagation_phase = Gtk.PropagationPhase.CAPTURE };
            pointer.motion.connect ((x, y) => {
                fullscreen_bar.offset = panel_offset ();
                fullscreen_bar.pointer (y);
            });
            overlay.add_controller (pointer);
        }

        public void set_full_screen (bool value) {
            full_screen = value;
            update_fullscreen_bar ();
        }

        private void update_fullscreen_bar () {
            fullscreen_bar.offset = panel_offset ();
            fullscreen_bar.set_active (full_screen && connected);
        }

        /* Where the other computer's panel ends in this window, so the bar does not cover its indicators: only another
         * Orbylis computer, paired or serving video to its users, is known to have one */
        private int panel_offset () {
            if (device.peer == "" && (endpoint.protocol != Protocol.STREAM || !host.password)) {
                return 0;
            }
            int width, height;
            view.get_remote_size (out width, out height);
            if (width <= 0 || height <= 0 || view.get_height () <= 0) {
                return 0;
            }
            var shown = double.min ((double) view.get_width () / width, (double) view.get_height () / height);
            var above = (view.get_height () - height * shown) / 2;
            return (int) Math.round (above + FullscreenBar.PANEL_HEIGHT * monitor_scale () * shown);
        }

        public void agent_acting () {
            agent_banner.visible = true;
        }

        private void on_agents () {
            if (!store.agents) {
                agent_banner.visible = false;
            }
        }

        private string key () {
            return Store.key (device.address, endpoint.protocol, endpoint.port);
        }

        public async void open () {
            login = store.login (key ());
            if (endpoint.protocol == Protocol.STREAM) {
                socket = null;
                if (device.peer != "") {
                    try {
                        socket = yield Orbylis.channel (device.peer);
                    } catch (Error e) {
                        /* Signing in with a password still works */
                        debug ("%s", e.message);
                    }
                }
                if (closed) {
                    return;
                }
                if (socket != null) {
                    start ();
                    return;
                }
                if (endpoint.port == Protocol.STREAM_DIRECT_PORT) {
                    host = yield Orbylis.host_info (device.address, endpoint.port);
                }
            }
            if (password == null) {
                password = yield Secrets.lookup (key ());
            }
            if (closed) {
                return;
            }
            /* RDP servers want to know who is asking from the start, and TailRemote's LAN / VPN mode wants its code */
            if ((endpoint.protocol == Protocol.RDP && (login.user == "" || password == null))
                || (needs_code () && password == null) || (host.password && login.user == "")) {
                ask (false);
                return;
            }
            start ();
        }

        private void start () {
            connected = false;
            blocked = "";
            stack.visible_child_name = "connecting";

            Session session;
            if (endpoint.protocol == Protocol.STREAM) {
                /* The video cannot change size on the way, and full screen must be sharp too */
                int width, height;
                monitor_size (out width, out height);
                var fingerprint = login.fingerprint != "" ? login.fingerprint : null;
                var user = socket == null && host.password ? login.user : null;
                session = new StreamSession (device.address, endpoint.port, socket, user,
                                             socket == null && needs_code () ? password : null, fingerprint, display,
                                             wanted_rate (), width, height, monitor_scale (),
                                             monitor_hdr ());
            } else if (endpoint.protocol == Protocol.VNC) {
                session = new VncSession (device.address, endpoint.port, login.user, password);
            } else {
                int width, height;
                wanted_size (out width, out height);
                session = new RdpSession (device.address, endpoint.port, login.user, login.domain, password,
                                          login.fingerprint, width, height);
            }

            session.connected.connect (() => {
                connected = true;
                stack.visible_child_name = "screen";
                update_fullscreen_bar ();
                view.grab_focus ();
                if (remember && password != null) {
                    Secrets.save.begin (key (), password);
                }
                store.set_login (key (), login);
                var stream = session as StreamSession;
                if (stream != null) {
                    screens (stream.get_displays (), stream.get_display () ?? "");
                }
            });
            session.ended.connect (on_ended);
            view.attach (session);
            session.start ();
        }

        private bool needs_code () {
            return endpoint.protocol == Protocol.STREAM && endpoint.port == Protocol.STREAM_DIRECT_PORT;
        }

        /* 120 frames a second where the screen here can show them */
        private int wanted_rate () {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var monitor = surface != null ? surface.display.get_monitor_at_surface (surface) : null;
            return monitor != null && monitor.refresh_rate >= 100000 ? 120 : 60;
        }

        public void choose_screen (string id) {
            if (id == display) {
                return;
            }
            display = id;
            view.detach ();
            start ();
        }

        public void toggle_statistics () {
            if (statistics_source != 0) {
                Source.remove (statistics_source);
                statistics_source = 0;
                statistics.visible = false;
                return;
            }
            statistics_source = Timeout.add_seconds (1, () => {
                var stream = view.session as StreamSession;
                int width, height;
                view.get_remote_size (out width, out height);
                statistics.label = stream != null ? stream.describe ()
                                                  : "%s  %d×%d".printf (endpoint.protocol.label (), width, height);
                statistics.visible = true;
                return Source.CONTINUE;
            });
        }

        private double monitor_scale () {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var monitor = surface != null ? surface.display.get_monitor_at_surface (surface) : null;
            return monitor != null ? monitor.scale : 1.0;
        }

        private bool monitor_hdr () {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var monitor = surface != null ? surface.display.get_monitor_at_surface (surface) : null;
            return monitor != null && monitor_is_hdr (monitor);
        }

        /* This monitor in real pixels, or 0 x 0 for whatever the other side has */
        private void monitor_size (out int width, out int height) {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var monitor = surface != null ? surface.display.get_monitor_at_surface (surface) : null;
            width = height = 0;
            if (monitor != null) {
                width = (int) Math.round (monitor.geometry.width * monitor.scale) & ~1;
                height = (int) Math.round (monitor.geometry.height * monitor.scale) & ~1;
            }
        }

        /* The size the screen will have here, in real pixels */
        private void wanted_size (out int width, out int height) {
            var surface = get_native () != null ? get_native ().get_surface () : null;
            var scale = surface != null ? surface.scale : 1.0;
            width = (int) Math.round (get_width () * scale) & ~1;
            height = (int) Math.round (get_height () * scale);
            if (width < 640 || height < 480) {
                width = 1280;
                height = 800;
            }
        }

        private void on_ended (int reason, string message) {
            if (closed) {
                return;
            }
            var was_connected = connected;
            connected = false;
            view.detach ();
            update_fullscreen_bar ();

            switch (reason) {
                case End.PASSWORD:
                    var refused = password != null;
                    password = null;
                    Secrets.forget.begin (key ());
                    ask (refused);
                    return;
                case End.CERTIFICATE:
                    ask_certificate (message);
                    return;
                case End.CLOSED:
                    if (was_connected) {
                        leave ();
                        return;
                    }
                    break;
            }
            problem.title = _("Could not connect to %s").printf (device.name);
            problem.description = message != "" ? message : _("Check that it is on and accepts remote connections.");
            blocked_message = problem.description;
            blocked = "failed";
            stack.visible_child_name = "problem";
        }

        private void ask (bool refused) {
            blocked_message = _("A password is needed. A person has to type it in Porthole.");
            blocked = "needs_person";
            var dialog = new PasswordDialog ((Gtk.Window) get_root (), device, endpoint.protocol, login.user,
                                             login.domain, refused, host.password ? host.users : null);
            dialog.answered.connect ((user, domain, given, keep) => {
                login.user = user;
                login.domain = domain;
                password = given;
                remember = keep;
                start ();
            });
            dialog.cancelled.connect (() => leave ());
            dialog.present ();
        }

        private void ask_certificate (string fingerprint) {
            blocked_message = _("Its certificate is not trusted yet. A person has to check it in Porthole.");
            blocked = "needs_person";
            var changed = login.fingerprint != "" && login.fingerprint != fingerprint;
            var dialog = new Granite.MessageDialog.with_image_from_icon_name (
                changed ? _("The certificate of %s has changed").printf (device.name)
                        : _("Is this really %s?").printf (device.name),
                changed ? _("This happens when it is reinstalled, but it can also mean something is in the middle. Its fingerprint is now:")
                        : _("Its certificate is not known yet. Its fingerprint is:"),
                changed ? "dialog-warning" : "security-high", Gtk.ButtonsType.CANCEL);
            dialog.transient_for = (Gtk.Window) get_root ();
            dialog.modal = true;
            var label = new Gtk.Label (fingerprint) { selectable = true, wrap = true, wrap_mode = Pango.WrapMode.CHAR };
            label.add_css_class ("monospace");
            dialog.custom_bin.append (label);
            var trust = dialog.add_button (_("Trust and Connect"), Gtk.ResponseType.ACCEPT);
            trust.add_css_class (changed ? Granite.CssClass.DESTRUCTIVE : Granite.CssClass.SUGGESTED);
            dialog.response.connect ((id) => {
                dialog.destroy ();
                if (id == Gtk.ResponseType.ACCEPT) {
                    login.fingerprint = fingerprint;
                    store.set_login (key (), login);
                    start ();
                } else {
                    leave ();
                }
            });
            dialog.present ();
        }

        public void close () {
            closed = true;
            store.notify["agents"].disconnect (on_agents);
            if (statistics_source != 0) {
                Source.remove (statistics_source);
                statistics_source = 0;
            }
            view.detach ();
            connected = false;
        }
    }
}
