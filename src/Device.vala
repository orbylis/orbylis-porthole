/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

namespace Porthole {
    public enum Protocol {
        RDP,
        VNC,
        /* Video over WebRTC, as TailRemote speaks it */
        STREAM;

        /* The port a computer's own LAN / VPN mode listens on, where it asks for an access code. On the tailnet it is
         * behind Tailscale Serve on port (), with a real certificate and nothing to type. */
        public const int STREAM_DIRECT_PORT = 7444;

        public string to_id () {
            switch (this) {
                case RDP:
                    return "rdp";
                case VNC:
                    return "vnc";
                default:
                    return "stream";
            }
        }

        public string label () {
            switch (this) {
                case RDP:
                    return "RDP";
                case VNC:
                    return "VNC";
                default:
                    return _("High Quality");
            }
        }

        public int port () {
            switch (this) {
                case RDP:
                    return 3389;
                case VNC:
                    return 5900;
                default:
                    return 7443;
            }
        }

        public static bool from_id (string id, out Protocol protocol) {
            protocol = id == "vnc" ? VNC : id == "stream" ? STREAM : RDP;
            return id == "rdp" || id == "vnc" || id == "stream";
        }
    }

    /* One way into a computer */
    public class Endpoint : Object {
        public Protocol protocol { get; construct; }
        public int port { get; construct; }

        public Endpoint (Protocol protocol, int port) {
            Object (protocol: protocol, port: port);
        }
    }

    /* A computer that can be connected to, from the tailnet or added by hand */
    public class Device : Object {
        public string name { get; set; default = ""; }
        public string address { get; set; default = ""; }
        public string os { get; set; default = ""; }
        /* Added by hand, so it is kept and can be removed */
        public bool saved { get; set; default = false; }
        public bool online { get; set; default = true; }
        /* Its id as a computer paired with this account, or "" */
        public string peer { get; set; default = ""; }
        public GenericArray<Endpoint> endpoints = new GenericArray<Endpoint> ();

        public Endpoint? endpoint (Protocol protocol) {
            for (int i = 0; i < endpoints.length; i++) {
                if (endpoints[i].protocol == protocol) {
                    return endpoints[i];
                }
            }
            return null;
        }

        public void add_endpoint (Protocol protocol, int port) {
            if (endpoint (protocol) == null) {
                endpoints.add (new Endpoint (protocol, port));
            }
        }
    }

    /* "host", "host:port", "[v6]:port" or a URL such as vnc://host:5901. Null when it names no host. */
    public Device? parse_address (string text, Protocol fallback) {
        var rest = text.strip ();
        var protocol = fallback;
        var scheme = rest.index_of ("://");
        if (scheme >= 0) {
            if (!Protocol.from_id (rest.substring (0, scheme).down (), out protocol)) {
                return null;
            }
            rest = rest.substring (scheme + 3);
        }
        if (rest.has_suffix ("/")) {
            rest = rest.substring (0, rest.length - 1);
        }

        var host = rest;
        var port = protocol.port ();
        string? port_text = null;
        if (rest.has_prefix ("[")) {
            var close = rest.index_of_char (']');
            if (close < 0) {
                return null;
            }
            host = rest.substring (1, close - 1);
            var after = rest.substring (close + 1);
            if (after.has_prefix (":")) {
                port_text = after.substring (1);
            } else if (after != "") {
                return null;
            }
        } else if (rest.index_of_char (':') >= 0 && rest.index_of_char (':') == rest.last_index_of_char (':')) {
            host = rest.substring (0, rest.index_of_char (':'));
            port_text = rest.substring (rest.index_of_char (':') + 1);
        }

        if (port_text != null) {
            uint64 number;
            if (!uint64.try_parse (port_text, out number) || number < 1 || number > 65535) {
                return null;
            }
            port = (int) number;
        } else if (protocol == Protocol.STREAM && !host.has_suffix (".ts.net")) {
            /* Added by hand and not behind Tailscale Serve: it is in LAN / VPN mode */
            port = Protocol.STREAM_DIRECT_PORT;
        }
        if (host == "" || host.index_of_char (' ') >= 0 || host.index_of_char ('/') >= 0
            || host.index_of_char ('@') >= 0) {
            return null;
        }

        var device = new Device () { name = host, address = host, saved = true };
        device.add_endpoint (protocol, port);
        return device;
    }
}
