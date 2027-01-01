/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

namespace Porthole {
    private class DeviceRow : Gtk.ListBoxRow {
        public Device device { get; construct; }

        public signal void open (Endpoint endpoint);
        public signal void forget ();

        public DeviceRow (Device device) {
            Object (device: device);
        }

        construct {
            var icon = new Gtk.Image.from_icon_name (device.os == "android" ? "phone" : "computer") {
                pixel_size = 32
            };
            var name = new Gtk.Label (device.name) { xalign = 0, ellipsize = Pango.EllipsizeMode.END };
            var address = new Gtk.Label (device.address) { xalign = 0, ellipsize = Pango.EllipsizeMode.END };
            address.add_css_class (Granite.CssClass.DIM);
            var labels = new Gtk.Box (Gtk.Orientation.VERTICAL, 0) { hexpand = true, valign = Gtk.Align.CENTER };
            labels.append (name);
            labels.append (address);

            var box = new Gtk.Box (Gtk.Orientation.HORIZONTAL, 12) {
                margin_top = 6, margin_bottom = 6, margin_start = 12, margin_end = 12
            };
            box.append (icon);
            box.append (labels);

            for (int i = 0; i < device.endpoints.length; i++) {
                var endpoint = device.endpoints[i];
                var button = new Gtk.Button.with_label (endpoint.protocol.label ()) {
                    valign = Gtk.Align.CENTER,
                    tooltip_text = _("Connect with %s").printf (endpoint.protocol.label ())
                };
                button.clicked.connect (() => open (endpoint));
                box.append (button);
            }
            if (device.saved) {
                var remove = new Gtk.Button.from_icon_name ("edit-delete-symbolic") {
                    valign = Gtk.Align.CENTER, tooltip_text = _("Remove")
                };
                remove.add_css_class ("flat");
                remove.clicked.connect (() => forget ());
                box.append (remove);
            }
            child = box;
        }
    }

    public class MainWindow : Gtk.ApplicationWindow {
        public Store store { get; construct; }
        public ConnectionPage? current { get { return connection; } }

        private Discovery discovery = new Discovery ();
        private Gtk.Stack stack;
        private Gtk.ListBox list;
        private Gtk.Label note;
        private Gtk.Spinner searching;
        private Gtk.Button back;
        private Gtk.Button add;
        private Gtk.Button refresh;
        private Gtk.Button fullscreen_button;
        private Gtk.MenuButton screen_button;
        private Gtk.HeaderBar header;
        private ConnectionPage? connection = null;
        private HashTable<string, DeviceRow> rows = new HashTable<string, DeviceRow> (str_hash, str_equal);

        public MainWindow (Gtk.Application application, Store store) {
            Object (application: application, store: store, default_width: 960, default_height: 640,
                    title: _("Porthole"));
        }

        construct {
            header = new Gtk.HeaderBar ();
            back = new Gtk.Button.from_icon_name ("go-previous-symbolic") {
                tooltip_text = _("Disconnect"), visible = false
            };
            back.clicked.connect (show_list);
            add = new Gtk.Button.from_icon_name ("list-add-symbolic") { tooltip_text = _("Add a computer") };
            add.clicked.connect (() => {
                var dialog = new AddDialog (this);
                dialog.added.connect ((device) => store.add (device));
                dialog.present ();
            });
            refresh = new Gtk.Button.from_icon_name ("view-refresh-symbolic") { tooltip_text = _("Look again") };
            refresh.clicked.connect (search);
            searching = new Gtk.Spinner ();
            fullscreen_button = new Gtk.Button.from_icon_name ("view-fullscreen-symbolic") {
                tooltip_text = _("Full screen (Ctrl+Alt+F)"), visible = false
            };
            fullscreen_button.clicked.connect (toggle_fullscreen);
            header.pack_start (back);
            screen_button = new Gtk.MenuButton () {
                icon_name = "video-display-symbolic", tooltip_text = _("Screen"), visible = false
            };
            header.pack_start (add);
            header.pack_end (refresh);
            header.pack_end (fullscreen_button);
            header.pack_end (screen_button);
            header.pack_end (searching);

            var agents = new Granite.SwitchModelButton (_("Let Agents Control Computers")) {
                description = _("Assistants and scripts on this computer can then connect, see the screen, type and click")
            };
            store.bind_property ("agents", agents, "active",
                                 BindingFlags.SYNC_CREATE | BindingFlags.BIDIRECTIONAL);
            var menu_box = new Gtk.Box (Gtk.Orientation.VERTICAL, 0) { margin_top = 6, margin_bottom = 6 };
            menu_box.append (agents);
            header.pack_end (new Gtk.MenuButton () {
                icon_name = "open-menu-symbolic", tooltip_text = _("Menu"), primary = true,
                popover = new Gtk.Popover () { child = menu_box, width_request = 300 }
            });
            titlebar = header;

            list = new Gtk.ListBox () { selection_mode = Gtk.SelectionMode.NONE };
            list.add_css_class (Granite.CssClass.CARD);
            list.set_sort_func ((a, b) => {
                return ((DeviceRow) a).device.name.collate (((DeviceRow) b).device.name);
            });
            var placeholder = new Granite.Placeholder (_("No Computers Yet")) {
                description = _("Computers on your tailnet that accept remote connections appear here. You can also add one by its address."),
                icon = new ThemedIcon ("computer")
            };
            list.set_placeholder (placeholder);

            note = new Gtk.Label (null) { wrap = true, xalign = 0, visible = false };
            note.add_css_class (Granite.CssClass.DIM);

            var box = new Gtk.Box (Gtk.Orientation.VERTICAL, 12) {
                margin_top = 24, margin_bottom = 24, margin_start = 24, margin_end = 24,
                valign = Gtk.Align.START, width_request = 320
            };
            box.append (note);
            box.append (list);
            var scroller = new Gtk.ScrolledWindow () {
                child = box, hscrollbar_policy = Gtk.PolicyType.NEVER
            };

            stack = new Gtk.Stack () { transition_type = Gtk.StackTransitionType.CROSSFADE };
            stack.add_named (scroller, "list");
            child = stack;

            discovery.found.connect ((device) => add_row (device));
            discovery.finished.connect ((problem) => {
                searching.spinning = false;
                note.label = problem ?? "";
                note.visible = problem != null;
            });
            store.changed.connect (search);

            var toggle = new SimpleAction ("fullscreen", null);
            toggle.activate.connect (toggle_fullscreen);
            add_action (toggle);
            var disconnect_action = new SimpleAction ("disconnect", null);
            disconnect_action.activate.connect (show_list);
            add_action (disconnect_action);
            var statistics = new SimpleAction ("statistics", null);
            statistics.activate.connect (() => {
                if (connection != null) {
                    connection.toggle_statistics ();
                }
            });
            add_action (statistics);
            var screen = new SimpleAction.stateful ("screen", VariantType.STRING, new Variant.string (""));
            screen.activate.connect ((id) => {
                screen.set_state (id);
                if (connection != null) {
                    connection.choose_screen (id.get_string ());
                    connection.view.grab_focus ();
                }
            });
            add_action (screen);

            notify["fullscreened"].connect (() => {
                header.visible = !fullscreened;
                if (connection != null) {
                    connection.set_full_screen (fullscreened);
                }
            });
            close_request.connect (() => {
                discovery.stop ();
                if (connection != null) {
                    connection.close ();
                }
                return false;
            });

            search ();
        }

        private void toggle_fullscreen () {
            if (connection == null) {
                return;
            }
            if (fullscreened) {
                unfullscreen ();
            } else {
                fullscreen ();
                connection.view.grab_focus ();
            }
        }

        private void search () {
            if (connection != null) {
                return;
            }
            /* One by one: ListBox.remove_all () takes the placeholder away too */
            foreach (var row in rows.get_values ()) {
                list.remove (row);
            }
            rows.remove_all ();
            foreach (var device in store.devices ()) {
                add_row (device);
            }
            searching.spinning = true;
            discovery.start ();
        }

        private void add_row (Device device) {
            var address = device.address.down ();
            var existing = rows[address];
            if (existing != null) {
                /* Saved by hand and found too: one row with both ways in */
                var merged = existing.device;
                for (int i = 0; i < device.endpoints.length; i++) {
                    merged.add_endpoint (device.endpoints[i].protocol, device.endpoints[i].port);
                }
                if (merged.os == "") {
                    merged.os = device.os;
                    merged.peer = device.peer;
                }
                list.remove (existing);
                device = merged;
            }
            var row = new DeviceRow (device);
            row.open.connect ((endpoint) => connect_to (row.device, endpoint));
            row.forget.connect (() => store.remove (row.device));
            row.activatable = false;
            rows[address] = row;
            list.append (row);
        }

        public void connect_to (Device device, Endpoint endpoint) {
            close_connection ();
            discovery.stop ();
            searching.spinning = false;

            connection = new ConnectionPage (device, endpoint, store);
            connection.leave.connect (show_list);
            connection.screens.connect (show_screens);
            stack.add_named (connection, "connection");
            stack.visible_child = connection;
            back.visible = fullscreen_button.visible = true;
            connection.set_full_screen (fullscreened);
            add.visible = refresh.visible = false;
            title = device.name;
            connection.open.begin ();
        }

        private void show_screens (string[] displays, string current) {
            var menu = new Menu ();
            foreach (var line in displays) {
                var parts = line.split ("\t", 2);
                var item = new MenuItem (parts[parts.length - 1], null);
                item.set_action_and_target_value ("win.screen", new Variant.string (parts[0]));
                menu.append_item (item);
            }
            ((SimpleAction) lookup_action ("screen")).set_state (new Variant.string (current));
            screen_button.menu_model = menu;
            screen_button.visible = displays.length > 1;
            connection.fullscreen_bar.screens.menu_model = menu;
            connection.fullscreen_bar.screens.visible = displays.length > 1;
        }

        public void disconnect_now () {
            show_list ();
        }

        /* A command is using the connection: say so */
        public void agent_acting () {
            if (connection != null) {
                connection.agent_acting ();
            }
        }

        private void close_connection () {
            screen_button.visible = false;
            if (connection != null) {
                connection.close ();
                connection.fullscreen_bar.close ();
                stack.remove (connection);
                connection = null;
                /* A picture of the other screen is not left behind */
                FileUtils.unlink (Agent.screenshot_path ());
            }
        }

        private void show_list () {
            if (connection == null) {
                return;
            }
            unfullscreen ();
            stack.visible_child_name = "list";
            close_connection ();
            back.visible = fullscreen_button.visible = false;
            add.visible = refresh.visible = true;
            title = _("Porthole");
            search ();
        }
    }
}
