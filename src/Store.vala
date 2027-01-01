/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * What is remembered: computers added by hand, and for each connection the user name and the certificate that was
 * accepted. Passwords are not here; they are in the keyring (Secrets).
 */

namespace Porthole {
    public class Login : Object {
        public string user { get; set; default = ""; }
        public string domain { get; set; default = ""; }
        public string fingerprint { get; set; default = ""; }
    }

    public class Store : Object {
        public string path { get; construct; }

        private GenericArray<Device> saved = new GenericArray<Device> ();
        private HashTable<string, Login> logins = new HashTable<string, Login> (str_hash, str_equal);

        public signal void changed ();

        /* Whether agents and scripts may see and control other computers (Agent). Off until a person turns it on. */
        public bool agents { get; set; default = false; }

        public Store (string path) {
            Object (path: path);
        }

        construct {
            load ();
            notify["agents"].connect (() => save ());
        }

        public static string key (string address, Protocol protocol, int port) {
            return "%s://%s:%d".printf (protocol.to_id (), address.down (), port);
        }

        public Device[] devices () {
            Device[] result = {};
            for (int i = 0; i < saved.length; i++) {
                result += saved[i];
            }
            return result;
        }

        public void add (Device device) {
            remove_address (device.address);
            device.saved = true;
            saved.add (device);
            save ();
            changed ();
        }

        public void remove (Device device) {
            remove_address (device.address);
            save ();
            changed ();
        }

        private void remove_address (string address) {
            for (int i = saved.length - 1; i >= 0; i--) {
                if (saved[i].address.down () == address.down ()) {
                    saved.remove_index (i);
                }
            }
        }

        public Login login (string key) {
            var found = logins[key];
            return found != null ? found : new Login ();
        }

        public void set_login (string key, Login login) {
            logins[key] = login;
            save ();
        }

        private void load () {
            var parser = new Json.Parser ();
            try {
                parser.load_from_file (path);
            } catch (Error e) {
                if (!(e is FileError.NOENT)) {
                    warning ("Could not read %s: %s", path, e.message);
                }
                return;
            }
            var root = parser.get_root ();
            if (root == null || root.get_node_type () != Json.NodeType.OBJECT) {
                return;
            }
            var object = root.get_object ();
            agents = object.get_boolean_member_with_default ("agents", false);
            if (object.has_member ("computers")) {
                foreach (var element in object.get_array_member ("computers").get_elements ()) {
                    var entry = element.get_object ();
                    Protocol protocol = Protocol.RDP;
                    if (entry == null
                        || !Protocol.from_id (entry.get_string_member_with_default ("protocol", ""), out protocol)) {
                        continue;
                    }
                    var address = entry.get_string_member_with_default ("address", "");
                    var port = (int) entry.get_int_member_with_default ("port", protocol.port ());
                    if (address == "") {
                        continue;
                    }
                    var device = new Device () {
                        name = entry.get_string_member_with_default ("name", address), address = address, saved = true
                    };
                    device.add_endpoint (protocol, port);
                    saved.add (device);
                }
            }
            if (object.has_member ("logins")) {
                var table = object.get_object_member ("logins");
                foreach (var name in table.get_members ()) {
                    var entry = table.get_object_member (name);
                    logins[name] = new Login () {
                        user = entry.get_string_member_with_default ("user", ""),
                        domain = entry.get_string_member_with_default ("domain", ""),
                        fingerprint = entry.get_string_member_with_default ("fingerprint", "")
                    };
                }
            }
        }

        private void save () {
            var builder = new Json.Builder ();
            builder.begin_object ();
            builder.set_member_name ("agents").add_boolean_value (agents);
            builder.set_member_name ("computers").begin_array ();
            for (int i = 0; i < saved.length; i++) {
                var endpoint = saved[i].endpoints[0];
                builder.begin_object ();
                builder.set_member_name ("name").add_string_value (saved[i].name);
                builder.set_member_name ("address").add_string_value (saved[i].address);
                builder.set_member_name ("protocol").add_string_value (endpoint.protocol.to_id ());
                builder.set_member_name ("port").add_int_value (endpoint.port);
                builder.end_object ();
            }
            builder.end_array ();
            builder.set_member_name ("logins").begin_object ();
            logins.foreach ((name, login) => {
                builder.set_member_name (name).begin_object ();
                builder.set_member_name ("user").add_string_value (login.user);
                builder.set_member_name ("domain").add_string_value (login.domain);
                builder.set_member_name ("fingerprint").add_string_value (login.fingerprint);
                builder.end_object ();
            });
            builder.end_object ();
            builder.end_object ();

            var generator = new Json.Generator () { pretty = true, root = builder.get_root () };
            try {
                DirUtils.create_with_parents (Path.get_dirname (path), 0700);
                FileUtils.set_contents_full (path, generator.to_data (null), -1, FileSetContentsFlags.CONSISTENT, 0600);
            } catch (Error e) {
                warning ("Could not save %s: %s", path, e.message);
            }
        }
    }
}
