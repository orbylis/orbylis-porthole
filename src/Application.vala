/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

namespace Porthole {
    public class Application : Gtk.Application {
        public const string ID = "org.orbylis.Porthole";

        private uint agent_object = 0;
        private Store? saved = null;

        /* One for the window and the commands, so both see the same switch */
        public Store store {
            get {
                if (saved == null) {
                    saved = new Store (Path.build_filename (Environment.get_user_config_dir (), "porthole",
                                                            "computers.json"));
                }
                return saved;
            }
        }

        public Application () {
            Object (application_id: ID, flags: ApplicationFlags.HANDLES_OPEN);
        }

        protected override void startup () {
            base.startup ();
            Granite.init ();
            Gtk.Window.set_default_icon_name (ID);

            var quit_action = new SimpleAction ("quit", null);
            quit_action.activate.connect (quit);
            add_action (quit_action);
            /* A service started for a command stays a moment for the next one, and then goes if it has no window */
            set_inactivity_timeout (2000);
            set_accels_for_action ("app.quit", { "<Control><Alt>q" });
            /* The other keys belong to the computer being controlled */
            set_accels_for_action ("win.fullscreen", { "<Control><Alt>f" });
            set_accels_for_action ("win.disconnect", { "<Control><Alt>d" });
            set_accels_for_action ("win.statistics", { "<Control><Alt>s" });
        }

        /* The main window if there is one: commands that only look do not make one */
        public MainWindow? main_window () {
            foreach (var open_window in get_windows ()) {
                if (open_window is MainWindow) {
                    return (MainWindow) open_window;
                }
            }
            return null;
        }

        public MainWindow window () {
            return main_window () ?? new MainWindow (this, store);
        }

        protected override void activate () {
            window ().present ();
        }

        /* rdp:// and vnc:// links */
        protected override void open (File[] files, string hint) {
            var main = window ();
            main.present ();
            var device = parse_address (files[0].get_uri (), Protocol.RDP);
            if (device != null) {
                main.connect_to (device, device.endpoints[0]);
            }
        }

        /* Commands arrive over D-Bus (Agent) */
        public override bool dbus_register (DBusConnection connection, string object_path) throws Error {
            base.dbus_register (connection, object_path);
            agent_object = connection.register_object (AGENT_PATH, new AgentService (this));
            return true;
        }

        public override void dbus_unregister (DBusConnection connection, string object_path) {
            if (agent_object != 0) {
                connection.unregister_object (agent_object);
                agent_object = 0;
            }
            base.dbus_unregister (connection, object_path);
        }
    }
}
