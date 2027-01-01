/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

using Porthole;

void test_addresses () {
    var device = parse_address ("desktop", Protocol.RDP);
    assert (device.address == "desktop" && device.endpoints[0].port == 3389);
    device = parse_address (" vnc://10.0.0.4:5901/ ", Protocol.RDP);
    assert (device.address == "10.0.0.4" && device.endpoints[0].port == 5901);
    assert (device.endpoints[0].protocol == Protocol.VNC);
    device = parse_address ("[fd7a::1]:3390", Protocol.RDP);
    assert (device.address == "fd7a::1" && device.endpoints[0].port == 3390);
    device = parse_address ("fd7a::1", Protocol.VNC);
    assert (device.address == "fd7a::1" && device.endpoints[0].port == 5900);
    assert (parse_address ("", Protocol.RDP) == null);
    assert (parse_address ("host:0", Protocol.RDP) == null);
    assert (parse_address ("host:70000", Protocol.RDP) == null);
    assert (parse_address ("two words", Protocol.RDP) == null);
    assert (parse_address ("http://host", Protocol.RDP) == null);
    assert (parse_address ("user@host", Protocol.RDP) == null);
}

void test_peers () {
    try {
        var peers = parse_peers ("""[
            {"name": "eagle", "dns_name": "eagle.example.ts.net", "ip": "100.64.0.1", "os": "linux", "online": true},
            {"name": "off", "ip": "100.64.0.2", "os": "linux", "online": false},
            {"name": "localhost", "dns_name": "phone.example.ts.net", "os": "android", "online": true},
            {"name": "bare", "ip": "100.64.0.3", "online": true},
            {"online": true}, 7
        ]""");
        assert (peers.length == 3);
        assert (peers[0].address == "eagle.example.ts.net");
        assert (peers[1].name == "phone");
        assert (peers[2].address == "100.64.0.3");
    } catch (Error e) {
        error ("%s", e.message);
    }
}

void test_store () {
    try {
        var dir = DirUtils.make_tmp ("porthole-test-XXXXXX");
        var path = Path.build_filename (dir, "computers.json");
        var store = new Store (path);
        var device = parse_address ("vnc://box:5902", Protocol.RDP);
        device.name = "The box";
        store.add (device);
        var key = Store.key ("box", Protocol.VNC, 5902);
        store.set_login (key, new Login () { user = "sam", fingerprint = "aa:bb" });

        var again = new Store (path);
        assert (again.devices ().length == 1);
        assert (again.devices ()[0].name == "The box");
        assert (again.devices ()[0].endpoint (Protocol.VNC).port == 5902);
        assert (again.login (key).user == "sam" && again.login (key).fingerprint == "aa:bb");
        again.remove (again.devices ()[0]);
        assert (new Store (path).devices ().length == 0);
        FileUtils.remove (path);
        DirUtils.remove (dir);
    } catch (Error e) {
        error ("%s", e.message);
    }
}

void test_listens () {
    try {
        var service = new SocketService ();
        var port = service.add_any_inet_port (null);
        service.incoming.connect ((connection) => {
            try {
                connection.output_stream.write_all ("RFB 003.008\n".data, null);
            } catch (Error e) {
                error ("%s", e.message);
            }
            return true;
        });
        var loop = new MainLoop ();
        check.begin (port, (obj, result) => {
            check.end (result);
            loop.quit ();
        });
        loop.run ();
        service.stop ();
    } catch (Error e) {
        error ("%s", e.message);
    }
}

async void check (uint16 port) {
    assert (yield Discovery.listens ("127.0.0.1", port, "RFB ", null));
    assert (!yield Discovery.listens ("127.0.0.1", port, "SSH-", null));
    assert (!yield Discovery.listens ("127.0.0.1", 1, "", null));
}

void test_commands () {
    try {
        var command = parse_command ({ "--list", "--json" });
        assert (command.name == "list" && command.args.length == 0);
        command = parse_command ({ "click", "10", "20", "--button", "right", "--double" });
        assert (command.name == "click" && command.args.length == 2 && command.button == "right" && command.twice);
        command = parse_command ({ "connect", "eagle", "--protocol", "vnc" });
        assert (command.protocol == "vnc" && command.args[0] == "eagle");
        command = parse_command ({ "type", "--", "--json" });
        assert (command.args.length == 1 && command.args[0] == "--json");
        var keys = parse_keys ("ctrl+shift+v");
        assert (keys.length == 3 && keys[0] == Gdk.Key.Control_L && keys[2] == Gdk.Key.v);
        assert (parse_keys ("Enter")[0] == Gdk.Key.Return);
    } catch (Error e) {
        error ("%s", e.message);
    }
    try {
        parse_keys ("ctrl+nothing_like_it");
        assert_not_reached ();
    } catch (AgentError e) {
        assert (e is AgentError.USAGE);
        assert (AgentError.code_of (e) == "usage" && AgentError.status_of (e) == 2);
    }
    assert (AgentError.status_of (new AgentError.AGENTS_OFF ("")) == 3);
}

/* Off until turned on, and kept */
void test_agents_switch () {
    try {
        var folder = DirUtils.make_tmp ("porthole-XXXXXX");
        var path = Path.build_filename (folder, "computers.json");
        assert (!new Store (path).agents);
        new Store (path).agents = true;
        assert (new Store (path).agents);
        FileUtils.unlink (path);
        DirUtils.remove (folder);
    } catch (Error e) {
        error ("%s", e.message);
    }
}

int main (string[] args) {
    Test.init (ref args);
    Test.add_func ("/porthole/addresses", test_addresses);
    Test.add_func ("/porthole/peers", test_peers);
    Test.add_func ("/porthole/store", test_store);
    Test.add_func ("/porthole/listens", test_listens);
    Test.add_func ("/porthole/commands", test_commands);
    Test.add_func ("/porthole/agents-switch", test_agents_switch);
    return Test.run ();
}
