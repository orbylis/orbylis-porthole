/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * Commands for agents and scripts: `flatpak run org.orbylis.Porthole <command>`. The command is passed to the app over
 * D-Bus, which starts it if need be, and the answer comes back as JSON in the reply (GApplication's own command line
 * cannot print through Flatpak's D-Bus filter). Listing is always allowed; seeing and controlling another computer
 * need the person's switch in the app, and the window says when an agent is at work.
 */

namespace Porthole {
    private const string AGENT_PATH = "/org/orbylis/Porthole/Agent";

    private const string USAGE = """Usage: org.orbylis.Porthole COMMAND

  list                          computers that can be connected to
  status                        whether agents are allowed, and what is connected
  connect NAME|ADDRESS|URL      [--protocol rdp|vnc|stream]
  disconnect
  screenshot                    saves a PNG and prints where
  click X Y                     [--button left|middle|right] [--double]; screenshot pixels
  move X Y
  scroll X Y STEPS              positive is down
  type TEXT                     use -- before text that starts with -
  key COMBINATION               Return, ctrl+c, super+Left, ...
""";

    /* Why a command did not work. The codes are stable; the messages are for reading. */
    public errordomain AgentError {
        USAGE,
        AGENTS_OFF,
        NOT_CONNECTED,
        NOT_FOUND,
        NEEDS_PERSON,
        FAILED;

        public static string code_of (Error e) {
            if (e is AgentError.USAGE) {
                return "usage";
            } else if (e is AgentError.AGENTS_OFF) {
                return "agents_off";
            } else if (e is AgentError.NOT_CONNECTED) {
                return "not_connected";
            } else if (e is AgentError.NOT_FOUND) {
                return "not_found";
            } else if (e is AgentError.NEEDS_PERSON) {
                return "needs_person";
            }
            return "failed";
        }

        public static int status_of (Error e) {
            return (e is AgentError) ? e.code + 2 : 1;
        }
    }

    public struct AgentCommand {
        public string name;
        public string[] args;
        public string protocol;
        public string button;
        public bool twice;
    }

    /* The words after the program's name */
    public AgentCommand parse_command (string[] words) throws AgentError {
        var command = AgentCommand () { name = "", args = {}, protocol = "", button = "left", twice = false };
        var options = true;
        string[] args = {};
        for (int i = 0; i < words.length; i++) {
            var word = words[i];
            if (command.name == "") {
                command.name = word.has_prefix ("--") ? word.substring (2) : word;
            } else if (options && word == "--") {
                options = false;
            } else if (options && word == "--json") {
                /* All answers are JSON */
            } else if (options && word == "--double") {
                command.twice = true;
            } else if (options && (word == "--protocol" || word == "--button")) {
                if (i + 1 >= words.length) {
                    throw new AgentError.USAGE ("%s needs a value".printf (word));
                }
                if (word == "--protocol") {
                    command.protocol = words[++i];
                } else {
                    command.button = words[++i];
                }
            } else {
                args += word;
            }
        }
        command.args = args;
        return command;
    }

    /* "ctrl+shift+v" as keysyms, in the order they are pressed */
    public uint[] parse_keys (string text) throws AgentError {
        uint[] keys = {};
        var parts = text == "+" ? new string[] { "plus" } : text.split ("+");
        foreach (var part in parts) {
            uint key;
            switch (part.down ()) {
                case "ctrl":
                case "control":
                    key = Gdk.Key.Control_L;
                    break;
                case "shift":
                    key = Gdk.Key.Shift_L;
                    break;
                case "alt":
                    key = Gdk.Key.Alt_L;
                    break;
                case "super":
                    key = Gdk.Key.Super_L;
                    break;
                case "enter":
                    key = Gdk.Key.Return;
                    break;
                case "esc":
                    key = Gdk.Key.Escape;
                    break;
                default:
                    key = Gdk.keyval_from_name (part);
                    break;
            }
            if (key == 0 || key == Gdk.Key.VoidSymbol) {
                throw new AgentError.USAGE ("There is no key called \"%s\"".printf (part));
            }
            keys += key;
        }
        return keys;
    }

    public class Agent : Object {
        private const uint CONNECT_SECONDS = 45;

        public Application app { get; construct; }

        public Agent (Application app) {
            Object (app: app);
        }

        /* The answer, as a JSON object */
        public async string run (AgentCommand command) throws Error {
            var builder = new Json.Builder ();
            builder.begin_object ();
            switch (command.name) {
                case "list":
                    yield list (builder);
                    break;
                case "status":
                    status (builder);
                    break;
                case "connect":
                    allowed ();
                    yield connect_to (command, builder);
                    break;
                case "disconnect":
                    allowed ();
                    connected ();
                    app.main_window ().disconnect_now ();
                    break;
                case "screenshot":
                    allowed ();
                    screenshot (builder);
                    break;
                case "click":
                case "move":
                case "scroll":
                    allowed ();
                    yield pointer (command);
                    break;
                case "type":
                    allowed ();
                    expect (command, 1);
                    var page = connected ();
                    app.window ().agent_acting ();
                    page.view.session.type_text (command.args[0]);
                    break;
                case "key":
                    allowed ();
                    expect (command, 1);
                    press_keys (parse_keys (command.args[0]));
                    break;
                default:
                    throw new AgentError.USAGE ("Unknown command \"%s\"".printf (command.name));
            }
            builder.end_object ();
            var generator = new Json.Generator () { root = builder.get_root () };
            return generator.to_data (null);
        }

        private static void expect (AgentCommand command, int count) throws AgentError {
            if (command.args.length != count) {
                throw new AgentError.USAGE ("%s takes %d argument(s)".printf (command.name, count));
            }
        }

        private void allowed () throws AgentError {
            if (!app.store.agents) {
                throw new AgentError.AGENTS_OFF (
                    "Agents may not control other computers. A person can allow it in Porthole's menu.");
            }
        }

        private ConnectionPage connected () throws AgentError {
            var main = app.main_window ();
            var page = main != null ? main.current : null;
            if (page == null || !page.connected || page.view.session == null) {
                throw new AgentError.NOT_CONNECTED ("No computer is connected");
            }
            return page;
        }

        /* Saved computers and those the tailnet has now, one entry for each address */
        private async GenericArray<Device> computers (out string? problem) {
            var all = new GenericArray<Device> ();
            var by_address = new HashTable<string, Device> (str_hash, str_equal);
            string? trouble = null;
            var discovery = new Discovery ();
            SourceFunc resume = computers.callback;
            ulong found = discovery.found.connect ((device) => merge (all, by_address, device));
            foreach (var device in app.store.devices ()) {
                merge (all, by_address, device);
            }
            ulong finished = discovery.finished.connect ((text) => {
                trouble = text;
                Idle.add ((owned) resume);
            });
            discovery.start ();
            yield;
            discovery.disconnect (found);
            discovery.disconnect (finished);
            problem = trouble;
            all.sort ((a, b) => a.name.collate (b.name));
            return all;
        }

        private static void merge (GenericArray<Device> all, HashTable<string, Device> by_address, Device device) {
            var address = device.address.down ();
            var known = by_address[address];
            if (known == null) {
                /* A copy: ways in are added to it, and the saved one must stay as it is */
                known = new Device () {
                    name = device.name, address = device.address, os = device.os, saved = device.saved,
                    peer = device.peer
                };
                by_address[address] = known;
                all.add (known);
            } else if (known.peer == "") {
                known.peer = device.peer;
                known.os = device.os != "" ? device.os : known.os;
            }
            for (int i = 0; i < device.endpoints.length; i++) {
                known.add_endpoint (device.endpoints[i].protocol, device.endpoints[i].port);
            }
        }

        private async void list (Json.Builder builder) {
            string? problem;
            var all = yield computers (out problem);
            builder.set_member_name ("computers").begin_array ();
            for (int i = 0; i < all.length; i++) {
                builder.begin_object ();
                builder.set_member_name ("name").add_string_value (all[i].name);
                builder.set_member_name ("address").add_string_value (all[i].address);
                builder.set_member_name ("os").add_string_value (all[i].os);
                builder.set_member_name ("saved").add_boolean_value (all[i].saved);
                builder.set_member_name ("protocols").begin_array ();
                for (int j = 0; j < all[i].endpoints.length; j++) {
                    builder.begin_object ();
                    builder.set_member_name ("id").add_string_value (all[i].endpoints[j].protocol.to_id ());
                    builder.set_member_name ("port").add_int_value (all[i].endpoints[j].port);
                    builder.end_object ();
                }
                builder.end_array ().end_object ();
            }
            builder.end_array ();
            if (problem != null) {
                builder.set_member_name ("problem").add_string_value (problem);
            }
        }

        private void status (Json.Builder builder) {
            var main = app.main_window ();
            var page = main != null ? main.current : null;
            var up = page != null && page.connected;
            builder.set_member_name ("agents").add_boolean_value (app.store.agents);
            builder.set_member_name ("connected").add_boolean_value (up);
            if (up && app.store.agents) {
                describe (builder, page);
            }
        }

        private static void describe (Json.Builder builder, ConnectionPage page) {
            int width, height;
            page.view.get_remote_size (out width, out height);
            builder.set_member_name ("name").add_string_value (page.device.name);
            builder.set_member_name ("address").add_string_value (page.device.address);
            builder.set_member_name ("protocol").add_string_value (page.endpoint.protocol.to_id ());
            builder.set_member_name ("width").add_int_value (width);
            builder.set_member_name ("height").add_int_value (height);
        }

        private async void find (AgentCommand command, out Device device, out Endpoint endpoint) throws Error {
            var wanted = command.args[0];
            var protocol = Protocol.RDP;
            var chosen = command.protocol != "";
            if (chosen && !Protocol.from_id (command.protocol, out protocol)) {
                throw new AgentError.USAGE ("The protocols are rdp, vnc and stream");
            }

            Device? match = null;
            if (!wanted.contains ("://")) {
                string? problem;
                var all = yield computers (out problem);
                for (int i = 0; i < all.length && match == null; i++) {
                    if (all[i].name.down () == wanted.down () || all[i].address.down () == wanted.down ()) {
                        match = all[i];
                    }
                }
            }
            /* Not one of those: an address, if it looks like one */
            if (match == null && (wanted.contains (".") || wanted.contains (":"))) {
                match = parse_address (wanted, protocol);
                if (match != null) {
                    match.saved = false;
                }
            }
            if (match == null) {
                throw new AgentError.NOT_FOUND ("There is no computer called \"%s\"".printf (wanted));
            }

            Endpoint? way = null;
            if (chosen) {
                way = match.endpoint (protocol);
            } else {
                /* The best first */
                foreach (var each in new Protocol[] { Protocol.STREAM, Protocol.RDP, Protocol.VNC }) {
                    way = way ?? match.endpoint (each);
                }
            }
            if (way == null) {
                throw new AgentError.NOT_FOUND ("%s does not offer that protocol".printf (match.name));
            }
            device = match;
            endpoint = way;
        }

        private async void connect_to (AgentCommand command, Json.Builder builder) throws Error {
            expect (command, 1);
            Device device;
            Endpoint endpoint;
            yield find (command, out device, out endpoint);
            /* The switch may have been turned off while looking */
            allowed ();

            var window = app.window ();
            var page = window.current;
            var there = page != null && page.connected && page.device.address.down () == device.address.down ()
                        && page.endpoint.protocol == endpoint.protocol && page.endpoint.port == endpoint.port;
            if (!there) {
                window.present ();
                window.connect_to (device, endpoint);
                page = window.current;
            }
            window.agent_acting ();

            for (uint i = 0; i < CONNECT_SECONDS * 10; i++) {
                if (window.current != page) {
                    throw new AgentError.FAILED ("The connection was closed");
                }
                if (page.blocked == "needs_person") {
                    throw new AgentError.NEEDS_PERSON (page.blocked_message);
                }
                if (page.blocked != "") {
                    throw new AgentError.FAILED (page.blocked_message);
                }
                int width, height;
                page.view.get_remote_size (out width, out height);
                if (page.connected && width > 0) {
                    describe (builder, page);
                    return;
                }
                yield pause (100);
            }
            throw new AgentError.FAILED ("The computer did not answer in time");
        }

        private void screenshot (Json.Builder builder) throws Error {
            var page = connected ();
            app.window ().agent_acting ();
            var texture = page.view.capture ();
            if (texture == null) {
                throw new AgentError.FAILED ("There is no picture yet");
            }
            var path = screenshot_path ();
            DirUtils.create_with_parents (Path.get_dirname (path), 0700);
            if (!texture.save_to_png (path)) {
                throw new AgentError.FAILED ("The picture could not be saved");
            }
            FileUtils.chmod (path, 0600);
            builder.set_member_name ("path").add_string_value (path);
            builder.set_member_name ("width").add_int_value (texture.width);
            builder.set_member_name ("height").add_int_value (texture.height);
        }

        /* The app's own runtime folder has the same path inside the sandbox and outside, and is gone at sign-out */
        public static string screenshot_path () {
            return Path.build_filename (Environment.get_user_runtime_dir (), "app", Application.ID, "screenshot.png");
        }

        private async void pointer (AgentCommand command) throws Error {
            var scrolling = command.name == "scroll";
            expect (command, scrolling ? 3 : 2);
            var page = connected ();
            int width, height;
            page.view.get_remote_size (out width, out height);
            int x = -1, y = -1;
            if (!int.try_parse (command.args[0], out x) || !int.try_parse (command.args[1], out y)
                || x < 0 || y < 0 || x >= width || y >= height) {
                throw new AgentError.USAGE ("A point within %d x %d is needed".printf (width, height));
            }
            app.window ().agent_acting ();
            var session = page.view.session;
            session.pointer (x, y, 0);
            if (scrolling) {
                int steps = 0;
                if (!int.try_parse (command.args[2], out steps) || steps == 0 || steps.abs () > 100) {
                    throw new AgentError.USAGE ("Between -100 and 100 steps are needed");
                }
                session.scroll (x, y, 0, steps);
                return;
            }
            if (command.name != "click") {
                return;
            }
            uint button;
            switch (command.button) {
                case "left":
                    button = 1;
                    break;
                case "middle":
                    button = 2;
                    break;
                case "right":
                    button = 4;
                    break;
                default:
                    throw new AgentError.USAGE ("The buttons are left, middle and right");
            }
            for (var i = 0; i < (command.twice ? 2 : 1); i++) {
                yield pause (30);
                connected ();
                session.pointer (x, y, button);
                yield pause (30);
                connected ();
                session.pointer (x, y, 0);
            }
        }

        private void press_keys (uint[] keys) throws Error {
            var page = connected ();
            var display = app.window ().get_display ();
            uint[] codes = {};
            foreach (var key in keys) {
                Gdk.KeymapKey[] mapped;
                if (!display.map_keyval (key, out mapped) || mapped.length == 0) {
                    throw new AgentError.USAGE ("The keyboard here has no %s key".printf (Gdk.keyval_name (key)));
                }
                codes += mapped[0].keycode;
            }
            app.window ().agent_acting ();
            for (int i = 0; i < keys.length; i++) {
                page.view.session.key (keys[i], codes[i], true);
            }
            for (int i = keys.length - 1; i >= 0; i--) {
                page.view.session.key (keys[i], codes[i], false);
            }
        }

        private static async void pause (uint milliseconds) {
            Timeout.add (milliseconds, pause.callback);
            yield;
        }
    }

    [DBus (name = "org.orbylis.Porthole.Agent1")]
    public class AgentService : Object {
        private unowned Application app;

        public AgentService (Application app) {
            this.app = app;
        }

        /* The words of a command; the exit status and the JSON to print come back */
        public async void run (string[] words, out int status, out string answer) throws Error {
            app.hold ();
            status = 0;
            try {
                if (words.length == 0) {
                    throw new AgentError.USAGE ("No command");
                }
                answer = yield new Agent (app).run (parse_command (words));
            } catch (Error e) {
                answer = error_json (e);
                status = AgentError.status_of (e);
            }
            /* After the reply has gone */
            Timeout.add (500, () => {
                app.release ();
                return Source.REMOVE;
            });
        }
    }

    private string error_json (Error e) {
        var builder = new Json.Builder ();
        builder.begin_object ().set_member_name ("error").begin_object ();
        builder.set_member_name ("code").add_string_value (AgentError.code_of (e));
        builder.set_member_name ("message").add_string_value (e.message);
        builder.end_object ().end_object ();
        var generator = new Json.Generator () { root = builder.get_root () };
        return generator.to_data (null);
    }

    /* The command line's side: hands the words to the app and prints its answer */
    public int send_command (string[] words) {
        if (words[0] == "help" || words[0] == "--help" || words[0] == "-h") {
            stdout.printf ("%s", USAGE);
            return 0;
        }
        try {
            var bus = Bus.get_sync (BusType.SESSION);
            var reply = bus.call_sync (Application.ID, AGENT_PATH, "org.orbylis.Porthole.Agent1", "Run",
                                       new Variant.tuple ({ new Variant.strv (words) }), new VariantType ("(is)"),
                                       DBusCallFlags.NONE, 90000);
            int status;
            string answer;
            reply.get ("(is)", out status, out answer);
            unowned FileStream to = status == 0 ? stdout : stderr;
            to.printf ("%s\n", answer);
            return status;
        } catch (Error e) {
            stderr.printf ("%s\n", error_json (new AgentError.FAILED ("Porthole could not be reached: %s", e.message)));
            return 1;
        }
    }
}
