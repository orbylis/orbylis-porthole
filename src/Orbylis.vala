/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * What is particular to other Orbylis computers: the ones paired with this account are reached through their pairing,
 * with no password; the rest ask who is signing in.
 */

namespace Porthole {
    [DBus (name = "org.orbylis.Pairing1")]
    private interface PairingService : Object {
        public abstract async string peers () throws Error;
        public abstract async string open_channel (string peer, string service) throws Error;
    }

    /* How a computer's video service wants to be signed in to */
    public class HostInfo : Object {
        public bool password = false;
        /* Who can sign in, with a password */
        public string[] users = {};
    }

    namespace Orbylis {
        private async PairingService pairing () throws Error {
            return yield Bus.get_proxy<PairingService> (BusType.SESSION, "org.orbylis.Pairing1",
                                                        "/org/orbylis/Pairing1", DBusProxyFlags.DO_NOT_LOAD_PROPERTIES);
        }

        /* The paired computers that are on: lower-case name -> id */
        public async HashTable<string, string> paired () {
            var found = new HashTable<string, string> (str_hash, str_equal);
            try {
                var service = yield pairing ();
                var parser = new Json.Parser ();
                parser.load_from_data (yield service.peers ());
                foreach (var element in parser.get_root ().get_array ().get_elements ()) {
                    var peer = element.get_object ();
                    if (peer.get_boolean_member_with_default ("online", false)) {
                        found[peer.get_string_member_with_default ("name", "").down ()] =
                            peer.get_string_member_with_default ("id", "");
                    }
                }
            } catch (Error e) {
                /* Not an Orbylis computer, or nothing paired */
                debug ("%s", e.message);
            }
            return found;
        }

        /* A socket that leads to the paired computer's desktop */
        public async string channel (string peer) throws Error {
            var service = yield pairing ();
            return yield service.open_channel (peer, "porthole");
        }

        private async Json.Object? get_json (Soup.Session session, string url) throws Error {
            var message = new Soup.Message ("GET", url);
            if (message == null) {
                return null;
            }
            /* Only names are read here and nothing is sent; signing in checks the certificate */
            message.accept_certificate.connect (() => true);
            var body = yield session.send_and_read_async (message, Priority.DEFAULT, null);
            if (message.status_code != 200 || body.get_size () > 1024 * 1024) {
                return null;
            }
            var parser = new Json.Parser ();
            parser.load_from_data ((string) body.get_data (), (ssize_t) body.get_size ());
            var root = parser.get_root ();
            return root != null && root.get_node_type () == Json.NodeType.OBJECT ? root.get_object () : null;
        }

        public async HostInfo host_info (string host, int port) {
            var info = new HostInfo ();
            var session = new Soup.Session () { timeout = 5 };
            var base_url = "https://%s:%d".printf (host.index_of_char (':') >= 0 ? "[%s]".printf (host) : host, port);
            try {
                var about = yield get_json (session, base_url + "/api/auth-info");
                if (about == null || !about.has_member ("methods")) {
                    return info;
                }
                foreach (var method in about.get_array_member ("methods").get_elements ()) {
                    info.password = info.password || method.get_string () == "password";
                }
                var users = info.password ? yield get_json (session, base_url + "/api/users") : null;
                if (users != null && users.has_member ("users")) {
                    string[] names = {};
                    foreach (var element in users.get_array_member ("users").get_elements ()) {
                        names += element.get_object ().get_string_member ("name");
                    }
                    info.users = names;
                }
            } catch (Error e) {
                debug ("%s", e.message);
            }
            return info;
        }
    }
}
