namespace Porthole {
    [CCode (cheader_filename = "porthole-session.h", cname = "PortholeSession", cprefix = "porthole_session_", type_id = "porthole_session_get_type ()")]
    public abstract class Session : GLib.Object {
        public void start ();
        public void close ();
        public void pointer (int x, int y, uint buttons);
        public void scroll (int x, int y, double dx, double dy);
        public void key (uint keyval, uint keycode, bool pressed);
        public void type_text (string text);
        public void set_clipboard (string text);
        public void resize (int width, int height);
        public GLib.Bytes? snapshot (out int width, out int height, out int stride);

        public signal void connected ();
        public signal void frame ();
        public signal void clipboard (string text);
        public signal void ended (int reason, string message);
    }

    [CCode (cheader_filename = "porthole-session.h", cname = "PortholeEnd", cprefix = "PORTHOLE_END_", has_type_id = false)]
    public enum End {
        CLOSED,
        FAILED,
        PASSWORD,
        CERTIFICATE
    }

    [CCode (cheader_filename = "porthole-vnc.h", cname = "PortholeVncSession", type_id = "porthole_vnc_session_get_type ()")]
    public class VncSession : Session {
        public VncSession (string host, int port, string? user, string? password);
    }

    [CCode (cheader_filename = "porthole-rdp.h", cname = "PortholeRdpSession", type_id = "porthole_rdp_session_get_type ()")]
    public class RdpSession : Session {
        public RdpSession (string host, int port, string? user, string? domain, string? password, string? fingerprint,
                           int width, int height);
    }

    [CCode (cheader_filename = "porthole-hdr.h")]
    public static bool monitor_is_hdr (Gdk.Monitor monitor);

    [CCode (cheader_filename = "porthole-stream.h", cname = "PortholeStreamSession", type_id = "porthole_stream_session_get_type ()")]
    public class StreamSession : Session {
        public StreamSession (string host, int port, string? socket, string? user, string? code, string? fingerprint,
                              string? display, int fps, int width, int height, double scale,
                              bool hdr);
        public unowned GLib.Object? get_paintable ();
        [CCode (array_length = false, array_null_terminated = true)]
        public string[] get_displays ();
        public string? get_display ();
        public string describe ();
    }

    [CCode (cheader_filename = "porthole-stream.h", cname = "porthole_stream_key_code")]
    public unowned string? stream_key_code (uint keycode);
}
