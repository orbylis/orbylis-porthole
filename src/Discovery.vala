/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * Which computers of the tailnet can be reached: Orbylis's Tailscale service names the ones that are on, and each is
 * asked whether it listens for RDP or VNC. Only done while someone is looking at the list.
 */

namespace Porthole {
    [DBus (name = "org.orbylis.Tailscale1")]
    private interface TailscaleService : Object {
        public abstract string state { owned get; }
        public abstract string peers { owned get; }
    }

    public struct Peer {
        public string name;
        public string address;
        public string os;
    }

    /* The peers that are on, from the service's JSON */
    public Peer[] parse_peers (string json) throws Error {
        var parser = new Json.Parser ();
        parser.load_from_data (json);
        var root = parser.get_root ();
        if (root == null || root.get_node_type () != Json.NodeType.ARRAY) {
            throw new IOError.INVALID_DATA ("The list of computers could not be read");
        }

        Peer[] peers = {};
        foreach (var element in root.get_array ().get_elements ()) {
            if (element.get_node_type () != Json.NodeType.OBJECT) {
                continue;
            }
            var object = element.get_object ();
            var online = object.get_boolean_member_with_default ("online", false);
            var dns = object.get_string_member_with_default ("dns_name", "");
            var ip = object.get_string_member_with_default ("ip", "");
            var name = object.get_string_member_with_default ("name", "");
            /* Tailscale's own placeholder for a phone */
            if (name == "localhost" && dns != "") {
                name = dns.split (".")[0];
            }
            var address = dns != "" ? dns : ip;
            if (online && address != "" && name != "") {
                peers += Peer () {
                    name = name, address = address, os = object.get_string_member_with_default ("os", "")
                };
            }
        }
        return peers;
    }

    public class Discovery : Object {
        private const uint TIMEOUT_SECONDS = 3;
        private const int AT_ONCE = 8;

        /* A computer that answered */
        public signal void found (Device device);
        public signal void finished (string? problem);

        private Cancellable? cancellable = null;
        private HashTable<string, string> paired = new HashTable<string, string> (str_hash, str_equal);

        public bool running { get; private set; default = false; }

        public void start () {
            stop ();
            cancellable = new Cancellable ();
            running = true;
            run.begin (cancellable);
        }

        public void stop () {
            if (cancellable != null) {
                cancellable.cancel ();
                cancellable = null;
            }
            running = false;
        }

        private async void run (Cancellable stopped) {
            string? problem = null;
            try {
                TailscaleService service = yield Bus.get_proxy (BusType.SESSION, "org.orbylis.tailscale",
                                                               "/org/orbylis/Tailscale1", DBusProxyFlags.NONE, stopped);
                if (service.state != "Running") {
                    problem = _("Tailscale is not connected. Turn it on in System Settings to find your computers.");
                } else {
                    var peers = parse_peers (service.peers);
                    paired = yield Orbylis.paired ();
                    int next = 0;
                    int busy = 0;
                    SourceFunc resume = run.callback;
                    bool waiting = false;
                    while ((next < peers.length || busy > 0) && !stopped.is_cancelled ()) {
                        while (next < peers.length && busy < AT_ONCE) {
                            var peer = peers[next++];
                            busy++;
                            probe.begin (peer, stopped, (obj, result) => {
                                probe.end (result);
                                busy--;
                                if (waiting) {
                                    waiting = false;
                                    Idle.add ((owned) resume);
                                }
                            });
                        }
                        if (busy > 0) {
                            resume = run.callback;
                            waiting = true;
                            yield;
                        }
                    }
                }
            } catch (Error e) {
                debug ("%s", e.message);
                problem = _("Computers on your tailnet could not be listed.");
            }
            if (!stopped.is_cancelled ()) {
                running = false;
                finished (problem);
            }
        }

        private async void probe (Peer peer, Cancellable stopped) {
            var device = new Device () { name = peer.name, address = peer.address, os = peer.os };
            var rdp = yield listens (peer.address, Protocol.RDP.port (), "", stopped);
            var vnc = yield listens (peer.address, Protocol.VNC.port (), "RFB ", stopped);
            if (rdp) {
                device.add_endpoint (Protocol.RDP, Protocol.RDP.port ());
            }
            if (vnc) {
                device.add_endpoint (Protocol.VNC, Protocol.VNC.port ());
            }
            /* Video: behind Tailscale Serve with a certificate for its name, or its LAN / VPN mode with one of its own */
            if (yield speaks_tailremote (peer.address, Protocol.STREAM.port (), "/api/device", true, stopped)) {
                device.add_endpoint (Protocol.STREAM, Protocol.STREAM.port ());
            } else if (yield speaks_tailremote (peer.address, Protocol.STREAM_DIRECT_PORT, "/api/auth-info", false,
                                                stopped)) {
                device.add_endpoint (Protocol.STREAM, Protocol.STREAM_DIRECT_PORT);
            }
            device.peer = paired[peer.name.down ()] ?? paired[peer.address.split (".")[0].down ()] ?? "";
            if (device.endpoints.length > 0 && !stopped.is_cancelled ()) {
                found (device);
            }
        }

        /* Whether what listens there answers as TailRemote does. Nothing is sent to it, so without `verify` any
         * certificate will do: connecting asks about it. */
        public static async bool speaks_tailremote (string host, int port, string path, bool verify,
                                                    Cancellable? stopped) {
            if (!yield listens (host, port, "", stopped)) {
                return false;
            }
            var session = new Soup.Session () { timeout = TIMEOUT_SECONDS };
            var authority = host.index_of_char (':') >= 0 ? "[%s]".printf (host) : host;
            var message = new Soup.Message ("GET", "https://%s:%d%s".printf (authority, port, path));
            if (message == null) {
                return false;
            }
            if (!verify) {
                message.accept_certificate.connect (() => true);
            }
            try {
                var body = yield session.send_and_read_async (message, Priority.DEFAULT, stopped);
                var parser = new Json.Parser ();
                parser.load_from_data ((string) body.get_data (), (ssize_t) body.get_size ());
                var root = parser.get_root ();
                return message.status_code == 200 && root != null && root.get_node_type () == Json.NodeType.OBJECT
                       && (root.get_object ().has_member ("deviceId") || root.get_object ().has_member ("name")
                           || root.get_object ().has_member ("hostname"));
            } catch (Error e) {
                return false;
            }
        }

        /* Whether something accepts connections there, and, for a protocol whose server speaks first, says `greeting` */
        public static async bool listens (string host, int port, string greeting, Cancellable? stopped) {
            var client = new SocketClient () { timeout = TIMEOUT_SECONDS, enable_proxy = false };
            try {
                var connection = yield client.connect_to_host_async (host, (uint16) port, stopped);
                var answered = true;
                if (greeting != "") {
                    var buffer = new uint8[greeting.length];
                    size_t read;
                    yield connection.input_stream.read_all_async (buffer, Priority.DEFAULT, stopped, out read);
                    answered = read == greeting.length && Memory.cmp (buffer, greeting.data, greeting.length) == 0;
                }
                yield connection.close_async ();
                return answered;
            } catch (Error e) {
                return false;
            }
        }
    }
}
