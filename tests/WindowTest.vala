/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * The app itself, against a VNC server and stand-ins for Tailscale, pairing and an Orbylis host, on a private bus.
 * Needs a display: it is skipped on a Wayland desktop someone is using, unless PORTHOLE_WINDOW_TEST is set.
 */

using Porthole;

[DBus (name = "org.orbylis.Tailscale1")]
public class FakeTailscale : Object {
    public string state { owned get; set; default = "Stopped"; }
    public string peers { owned get; set; default = "[]"; }
}

[DBus (name = "org.orbylis.Pairing1")]
public class FakePairing : Object {
    public bool channels = true;

    public string peers () throws Error {
        return """[{"name": "fake", "id": "p1", "online": true}]""";
    }

    public string open_channel (string peer, string service) throws Error {
        if (!channels) {
            throw new IOError.NOT_FOUND ("No channel");
        }
        return Path.build_filename (Environment.get_tmp_dir (), "porthole-no-such.sock");
    }
}

/* Where the stand-in computer answers; 127.0.0.1 may already have servers of its own */
const string PEER = "127.0.0.77";
const string PASSWORD = "not-secret";

delegate bool Condition ();

void wait_for (owned Condition condition, string what, int seconds = 20) {
    var end = get_monotonic_time () + seconds * 1000000;
    while (!condition ()) {
        if (get_monotonic_time () > end) {
            error ("Timed out waiting for %s", what);
        }
        MainContext.default ().iteration (false);
        Thread.usleep (2000);
    }
}

void settle (int milliseconds = 300) {
    var end = get_monotonic_time () + milliseconds * 1000;
    wait_for (() => get_monotonic_time () > end, "a moment");
}

/* Every widget of `type` under `root`, itself included */
GenericArray<Gtk.Widget> find (Gtk.Widget root, Type type) {
    var found = new GenericArray<Gtk.Widget> ();
    collect (root, type, found);
    return found;
}

void collect (Gtk.Widget root, Type type, GenericArray<Gtk.Widget> found) {
    if (root.get_type ().is_a (type)) {
        found.add (root);
    }
    for (var child = root.get_first_child (); child != null; child = child.get_next_sibling ()) {
        collect (child, type, found);
    }
}

Gtk.Window? toplevel (Type type) {
    var all = Gtk.Window.get_toplevels ();
    for (uint i = 0; i < all.get_n_items (); i++) {
        var window = (Gtk.Window) all.get_item (i);
        if (window.get_type ().is_a (type) && window.visible) {
            return window;
        }
    }
    return null;
}

/* The dialog, once it has finished appearing: answering one half way up upsets X */
Gtk.Window dialog (Type type, string what) {
    wait_for (() => toplevel (type) != null, what);
    settle (600);
    return toplevel (type);
}

/* By its label, tooltip or the words inside it */
Gtk.Button? find_button (Gtk.Widget root, string text) {
    var buttons = find (root, typeof (Gtk.Button));
    foreach (unowned var widget in buttons.data) {
        var candidate = (Gtk.Button) widget;
        if (candidate.label == text || candidate.tooltip_text == text) {
            return candidate;
        }
        var labels = find (candidate, typeof (Gtk.Label));
        foreach (unowned var label in labels.data) {
            if (((Gtk.Label) label).label == text) {
                return candidate;
            }
        }
    }
    return null;
}

Gtk.Button button (Gtk.Widget root, string text) {
    var found = find_button (root, text);
    if (found == null) {
        error ("There is no button \"%s\"", text);
    }
    return found;
}

/* The list row that shows `name` */
Gtk.Widget? row (Gtk.Widget root, string name) {
    var widgets = find (root, typeof (Gtk.ListBoxRow));
    foreach (unowned var widget in widgets.data) {
        var labels = find (widget, typeof (Gtk.Label));
        foreach (unowned var label in labels.data) {
            if (((Gtk.Label) label).label == name) {
                return widget;
            }
        }
    }
    return null;
}

/* A VNC server of its own, ending with the test */
class Server {
    public int port;
    private Subprocess process;
    private DataInputStream output;
    public StringBuilder log = new StringBuilder ();

    public Server (string helper, string? password = null) throws Error {
        var listener = new SocketListener ();
        port = listener.add_any_inet_port (null);
        listener.close ();
        string[] argv = { helper, "127.0.0.1", port.to_string () };
        if (password != null) {
            argv += password;
        }
        process = new Subprocess.newv (argv, SubprocessFlags.STDOUT_PIPE | SubprocessFlags.STDERR_SILENCE);
        output = new DataInputStream (process.get_stdout_pipe ());
        string? line;
        while ((line = output.read_line ()) != null && line != "ready") {
        }
        read.begin ();
    }

    private async void read () {
        try {
            string? line;
            while ((line = yield output.read_line_async ()) != null) {
                log.append (line + "\n");
            }
        } catch (Error e) {
            debug ("%s", e.message);
        }
    }

    public bool got (string part) {
        return part in log.str;
    }

    public void stop () {
        process.force_exit ();
    }
}

/* The agent's answer, or its error's code */
string command (Porthole.Application app, string[] words) {
    string? answer = null;
    new Agent (app).run.begin (parse_or_fail (words), (object, result) => {
        try {
            answer = ((Agent) object).run.end (result);
        } catch (Error e) {
            answer = AgentError.code_of (e);
        }
    });
    wait_for (() => answer != null, string.joinv (" ", words), 60);
    return answer;
}

AgentCommand parse_or_fail (string[] words) {
    try {
        return parse_command (words);
    } catch (Error e) {
        error ("%s", e.message);
    }
}

/* What `org.orbylis.Porthole <words>` does in another process: its exit status */
int command_line (string[] words) {
    string[] copy = words;
    int status = -1;
    var done = false;
    var thread = new Thread<void> ("command", () => {
        status = send_command (copy);
        AtomicInt.set (ref command_done, 1);
    });
    wait_for (() => AtomicInt.get (ref command_done) == 1, string.joinv (" ", words), 60);
    thread.join ();
    command_done = 0;
    done = true;
    assert (done);
    return status;
}

int command_done = 0;

/* A way in that says it is there: enough for discovery */
SocketService? listener (string address, uint16 port, string greeting) {
    var service = new SocketService ();
    try {
        service.add_address (new InetSocketAddress.from_string (address, port), SocketType.STREAM,
                             SocketProtocol.TCP, null, null);
    } catch (Error e) {
        warning ("%s", e.message);
        return null;
    }
    service.incoming.connect ((connection) => {
        try {
            if (greeting != "") {
                connection.output_stream.write_all (greeting.data, null);
            }
            connection.close ();
        } catch (Error e) {
            debug ("%s", e.message);
        }
        return true;
    });
    return service;
}

/* An Orbylis host that wants a password and turns every one down */
Soup.Server? video_host (string folder) {
    try {
        var cert = Path.build_filename (folder, "host.crt");
        var key = Path.build_filename (folder, "host.key");
        new Subprocess.newv ({ "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj",
                               "/CN=porthole-test", "-keyout", key, "-out", cert },
                             SubprocessFlags.STDERR_SILENCE).wait_check ();
        var server = (Soup.Server) Object.new (typeof (Soup.Server), "tls-certificate",
                                               new TlsCertificate.from_files (cert, key));
        server.add_handler (null, (self, message, path, query) => {
            var body = path == "/api/auth-info" ? """{"name": "fake", "methods": ["password"]}"""
                       : path == "/api/users" ? """{"users": [{"name": "ann"}, {"name": "bo"}]}""" : "{}";
            message.set_status (path == "/api/auth-info" || path == "/api/users" ? 200 : 401, null);
            message.set_response ("application/json", Soup.MemoryUse.COPY, body.data);
        });
        server.listen (new InetSocketAddress.from_string (PEER, 7444), Soup.ServerListenOptions.HTTPS);
        return server;
    } catch (Error e) {
        warning ("No stand-in video host: %s", e.message);
        return null;
    }
}

/* Keys, pointer, wheel and focus, as GTK would hand them to the view */
void use_view (RemoteView view) {
    var controllers = view.observe_controllers ();
    for (uint i = 0; i < controllers.get_n_items (); i++) {
        var controller = controllers.get_item (i);
        if (controller is Gtk.EventControllerKey) {
            var keys = (Gtk.EventControllerKey) controller;
            keys.key_pressed (Gdk.Key.q, 24, 0);
            keys.key_released (Gdk.Key.q, 24, 0);
            keys.key_pressed (Gdk.Key.Shift_L, 50, 0);
        } else if (controller is Gtk.EventControllerMotion) {
            ((Gtk.EventControllerMotion) controller).enter (10, 10);
            ((Gtk.EventControllerMotion) controller).motion (view.get_width () / 2, view.get_height () / 2);
        } else if (controller is Gtk.EventControllerScroll) {
            ((Gtk.EventControllerScroll) controller).scroll (0, 2);
        } else if (controller is Gtk.GestureClick) {
            ((Gtk.GestureClick) controller).pressed (1, 20, 20);
            ((Gtk.GestureClick) controller).released (1, 20, 20);
        } else if (controller is Gtk.GestureDrag) {
            ((Gtk.GestureDrag) controller).drag_update (5, 5);
            ((Gtk.GestureDrag) controller).drag_end (5, 5);
        } else if (controller is Gtk.EventControllerFocus) {
            view.get_clipboard ().set_text ("from here");
            ((Gtk.EventControllerFocus) controller).enter ();
            settle ();
            /* Lets go of the Shift still held */
            ((Gtk.EventControllerFocus) controller).leave ();
        }
    }
}

void run_app (string folder, string helper) throws Error {
    var tailscale = new FakeTailscale ();
    var pairing = new FakePairing ();
    var bus = Bus.get_sync (BusType.SESSION);
    bus.register_object ("/org/orbylis/Tailscale1", tailscale);
    bus.register_object ("/org/orbylis/Pairing1", pairing);
    Bus.own_name_on_connection (bus, "org.orbylis.tailscale", BusNameOwnerFlags.NONE);
    Bus.own_name_on_connection (bus, "org.orbylis.Pairing1", BusNameOwnerFlags.NONE);
    settle ();

    var app = new Porthole.Application ();
    app.register ();
    app.activate ();
    var window = app.main_window ();
    assert (window != null && app.window () == window);
    wait_for (() => {
        var labels = find (window, typeof (Gtk.Label));
        foreach (unowned var label in labels.data) {
            if ("Tailscale is not connected" in ((Gtk.Label) label).label) {
                return true;
            }
        }
        return false;
    }, "the note about Tailscale");

    /* Found on the tailnet, with every way in that answers */
    printerr ("# Found on the tailnet, with every way in that answers\n");
    var rdp_port = listener (PEER, 3389, "");
    var vnc_port = listener (PEER, 5900, "RFB 003.008\n");
    var host = video_host (folder);
    tailscale.peers = """[{"name": "fake", "ip": "127.0.0.77", "os": "linux", "online": true},
                          {"name": "away", "ip": "127.0.0.78", "online": false}]""";
    tailscale.state = "Running";
    bus.emit_signal (null, "/org/orbylis/Tailscale1", "org.freedesktop.DBus.Properties", "PropertiesChanged",
                     new Variant.parsed ("('org.orbylis.Tailscale1', {'State': <'Running'>, 'Peers': <%s>}, @as [])",
                                         tailscale.peers));
    settle ();
    button (window, "Look again").clicked ();
    wait_for (() => row (window, "fake") != null, "the computer on the tailnet");

    /* Added by hand */
    printerr ("# Added by hand\n");
    var server = new Server (helper);
    button (window, "Add a computer").clicked ();
    var add = (AddDialog) dialog (typeof (AddDialog), "the question of what to add");
    var entries = find (add, typeof (Gtk.Entry));
    ((Gtk.Entry) entries[0]).text = "127.0.0.1:%d".printf (server.port);
    ((Gtk.Entry) entries[1]).text = "study";
    ((Gtk.DropDown) find (add, typeof (Gtk.DropDown))[0]).selected = 1;
    add.response (Gtk.ResponseType.ACCEPT);
    wait_for (() => row (window, "study") != null, "the added computer");

    /* Nothing is looked at or touched while agents are not allowed */
    printerr ("# Nothing is looked at or touched while agents are not allowed\n");
    assert ("\"connected\":false" in command (app, { "status" }));
    assert ("study" in command (app, { "list" }));
    assert (command (app, { "connect", "study" }) == "agents_off");
    assert (command (app, { "screenshot" }) == "agents_off");

    /* Connected by the person */
    printerr ("# Connected by the person\n");
    button (row (window, "study"), "VNC").clicked ();
    var page = window.current;
    wait_for (() => page.connected, "the VNC connection");
    var view = page.view;
    wait_for (() => {
        int w, h;
        view.get_remote_size (out w, out h);
        return w == 640 && h == 480 && view.get_width () > 0;
    }, "the picture");
    use_view (view);
    wait_for (() => server.got ("key 71\n") && server.got ("key ffe1\n") && server.got ("pointer "), "the input");
    window.activate_action ("fullscreen", null);
    var bar = page.fullscreen_bar;
    /* As the window does when the display server grants it, which a test display with no window manager never does */
    page.set_full_screen (true);
    /* The keys are said, and the bar comes down only for a pointer that rests at the top */
    assert (bar.hint.visible && bar.hint.reveal_child && !bar.bar.reveal_child);
    bar.pointer (0);
    bar.pointer (200);
    settle ();
    assert (!bar.bar.reveal_child);
    bar.pointer (0);
    bar.pointer (0);
    wait_for (() => bar.bar.reveal_child, "the bar");
    bar.pointer (20);
    assert (bar.bar.reveal_child);
    bar.pointer (400);
    assert (!bar.bar.reveal_child);
    bar.pin.active = true;
    bar.pointer (400);
    assert (bar.bar.reveal_child);
    wait_for (() => !bar.hint.reveal_child, "the hint to go");
    window.activate_action ("fullscreen", null);
    page.set_full_screen (false);
    assert (!bar.bar.visible && !bar.hint.visible);
    bar.pointer (0);

    server.stop ();
    window.activate_action ("statistics", null);
    /* The server has gone: back to the list */
    printerr ("# The server has gone: back to the list\n");
    wait_for (() => window.current == null, "the list after the server left");

    server = new Server (helper);
    var address = "vnc://127.0.0.1:%d".printf (server.port);
    window.store.agents = true;
    assert (command (app, { "screenshot" }) == "not_connected");
    assert (command (app, { "disconnect" }) == "not_connected");
    assert (command (app, { "connect", "nobody" }) == "not_found");
    assert (command (app, { "connect" }) == "usage");
    assert (command (app, { "dance" }) == "usage");
    assert ("\"width\":640" in command (app, { "connect", address }));
    assert ("\"connected\":true" in command (app, { "status" }));
    assert ("\"width\":640" in command (app, { "connect", address }));
    assert ("screenshot.png" in command (app, { "screenshot" }));
    assert (FileUtils.test (Agent.screenshot_path (), FileTest.EXISTS));
    assert (command (app, { "click", "100", "50", "--button", "right", "--double" }) == "{}");
    assert (command (app, { "move", "10", "10" }) == "{}");
    assert (command (app, { "scroll", "10", "10", "-2" }) == "{}");
    assert (command (app, { "type", "hi" }) == "{}");
    assert (command (app, { "key", "ctrl+c" }) == "{}");
    wait_for (() => server.got ("key 68\n") && server.got ("key ffe3\n") && server.got ("pointer 4 100 50"),
              "the agent's input");
    assert (command (app, { "click", "5000", "5" }) == "usage");
    assert (command (app, { "click", "x", "5" }) == "usage");
    assert (command (app, { "key", "hyper+nothing" }) == "usage");
    assert (command (app, { "type" }) == "usage");

    /* The same through the app's bus name, as the command line does it */
    printerr ("# The same through the app's bus name, as the command line does it\n");
    assert (command_line ({ "help" }) == 0);
    assert (command_line ({ "status" }) == 0);
    assert (command_line ({ "dance" }) == 2);

    /* The person stops the agent */
    printerr ("# The person stops the agent\n");
    button (window.current, "Stop").clicked ();
    assert (!window.store.agents);
    window.store.agents = true;
    window.activate_action ("disconnect", null);
    assert (window.current == null);
    assert (!FileUtils.test (Agent.screenshot_path (), FileTest.EXISTS));
    server.stop ();

    /* A password: asked for, refused, then taken. An agent may not answer. */
    printerr ("# A password: asked for, refused, then taken. An agent may not answer.\n");
    var locked = new Server (helper, PASSWORD);
    assert (command (app, { "connect", "127.0.0.1:%d".printf (locked.port), "--protocol", "vnc" }) == "needs_person");
    var ask = (PasswordDialog) dialog (typeof (PasswordDialog), "the password question");
    ((Gtk.PasswordEntry) find (ask, typeof (Gtk.PasswordEntry))[0]).text = "wrong";
    ask.response (Gtk.ResponseType.ACCEPT);
    ask = (PasswordDialog) dialog (typeof (PasswordDialog), "the question again");
    ((Gtk.PasswordEntry) find (ask, typeof (Gtk.PasswordEntry))[0]).text = PASSWORD;
    ((Gtk.CheckButton) find (ask, typeof (Gtk.CheckButton))[0]).active = true;
    ask.response (Gtk.ResponseType.ACCEPT);
    wait_for (() => window.current != null && window.current.connected, "the connection with a password");
    command (app, { "disconnect" });
    locked.stop ();

    /* Nothing listening: said so, and it can be tried again */
    printerr ("# Nothing listening: said so, and it can be tried again\n");
    assert (command (app, { "connect", "vnc://127.0.0.1:1" }) == "failed");
    button (window.current, "Try Again").clicked ();
    settle (1000);
    wait_for (() => window.current.blocked == "failed", "the second failure");
    /* Left while the next attempt is still getting going: nothing more may come of it */
    button (window.current, "Try Again").clicked ();
    window.disconnect_now ();

    /* RDP asks who from the start */
    printerr ("# RDP asks who from the start\n");
    var rdp = parse_address ("127.0.0.1:1", Protocol.RDP);
    window.connect_to (rdp, rdp.endpoints[0]);
    dialog (typeof (PasswordDialog), "who is signing in").destroy ();
    window.disconnect_now ();
    window.connect_to (rdp, rdp.endpoints[0]);
    ask = (PasswordDialog) dialog (typeof (PasswordDialog), "who is signing in");
    ((Gtk.Entry) find (ask, typeof (Gtk.Entry))[0]).text = "ann";
    ((Gtk.PasswordEntry) find (ask, typeof (Gtk.PasswordEntry))[0]).text = "nothing";
    ask.response (Gtk.ResponseType.ACCEPT);
    wait_for (() => window.current.blocked == "failed", "the RDP failure", 60);
    window.disconnect_now ();

    /* An Orbylis computer: the pairing's way first, else a person and their password */
    printerr ("# An Orbylis computer: the pairing's way first, else a person and their password\n");
    if (host != null && rdp_port != null && vnc_port != null) {
        button (window, "Look again").clicked ();
        wait_for (() => row (window, "fake") != null && find_button (row (window, "fake"), "High Quality") != null,
                  "the video way in");
        button (row (window, "fake"), "High Quality").clicked ();
        wait_for (() => window.current.blocked == "failed", "the paired way failing", 60);
        window.disconnect_now ();

        pairing.channels = false;
        wait_for (() => row (window, "fake") != null && find_button (row (window, "fake"), "High Quality") != null,
                  "the list again");
        button (row (window, "fake"), "High Quality").clicked ();
        ask = (PasswordDialog) dialog (typeof (PasswordDialog), "the person to pick");
        ((Gtk.PasswordEntry) find (ask, typeof (Gtk.PasswordEntry))[0]).text = "nothing";
        ask.response (Gtk.ResponseType.ACCEPT);
        settle (2000);
        var again = toplevel (typeof (PasswordDialog)) as PasswordDialog;
        if (again != null) {
            again.response (Gtk.ResponseType.CANCEL);
        }
        window.disconnect_now ();
        host.disconnect ();
    }

    /* Links, and forgetting a computer */
    printerr ("# Links, and forgetting a computer\n");
    app.open ({ File.new_for_uri ("vnc://127.0.0.1:1") }, "");
    wait_for (() => window.current != null && window.current.blocked == "failed", "the link");
    window.disconnect_now ();
    wait_for (() => row (window, "study") != null, "the saved computer");
    button (row (window, "study"), "Remove").clicked ();
    wait_for (() => row (window, "study") == null, "it to be forgotten");

    window.close ();
    app.activate_action ("quit", null);
    settle ();
}

int main (string[] args) {
    if (Environment.get_variable ("WAYLAND_DISPLAY") != null
        && Environment.get_variable ("PORTHOLE_WINDOW_TEST") == null) {
        print ("Skipped on a desktop in use; set PORTHOLE_WINDOW_TEST to run it\n");
        return 77;
    }
    try {
        var folder = DirUtils.make_tmp ("porthole-window-XXXXXX");
        Environment.set_variable ("XDG_CONFIG_HOME", folder, true);
        Environment.set_variable ("XDG_DATA_HOME", folder, true);
        Environment.set_variable ("GSETTINGS_BACKEND", "memory", true);
        var display = Environment.get_variable ("DISPLAY");
        var dbus = new TestDBus (TestDBusFlags.NONE);
        dbus.up ();
        if (display != null) {
            Environment.set_variable ("DISPLAY", display, true);
        }
        if (!Gtk.init_check ()) {
            print ("Skipped: there is no display\n");
            dbus.stop ();
            return 77;
        }
        /* A keyring that is not there, and the like, are warnings the app lives with */
        Log.set_always_fatal (LogLevelFlags.LEVEL_ERROR);
        run_app (folder, args[1]);
        dbus.stop ();
    } catch (Error e) {
        error ("%s", e.message);
    }
    return 0;
}
