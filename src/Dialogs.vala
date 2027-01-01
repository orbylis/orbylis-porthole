/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

namespace Porthole {
    public class PasswordDialog : Granite.Dialog {
        private Gtk.Entry user_entry;
        private Gtk.Entry domain_entry;
        private Gtk.PasswordEntry password_entry;
        private Gtk.CheckButton remember;

        public signal void answered (string user, string domain, string password, bool remember);
        public signal void cancelled ();

        public PasswordDialog (Gtk.Window parent, Device device, Protocol protocol, string user, string domain,
                               bool refused, string[]? users = null) {
            Object (transient_for: parent, modal: true);
            /* Another Orbylis computer: pick who, type their password. Otherwise TailRemote's access code. */
            var code = protocol == Protocol.STREAM && users == null;
            Gtk.DropDown? who = null;
            if (users != null && users.length > 0) {
                who = new Gtk.DropDown.from_strings (users);
                for (int i = 0; i < users.length; i++) {
                    if (users[i] == user) {
                        who.selected = i;
                    }
                }
            }

            var title = new Granite.HeaderLabel (_("Sign In to %s").printf (device.name)) {
                secondary_text = code
                                     ? (refused ? _("That access code was not accepted.")
                                                : _("Type the access code shown by TailRemote on that computer."))
                                 : refused ? _("That user name or password was not accepted.")
                                         : protocol == Protocol.VNC ? _("Leave the user name empty if the server only asks for a password.")
                                                                    : null
            };

            user_entry = new Gtk.Entry () { text = user, activates_default = true, placeholder_text = _("User name"),
                                          visible = !code && who == null };
            domain_entry = new Gtk.Entry () {
                text = domain, activates_default = true, placeholder_text = _("Domain (optional)"),
                visible = protocol == Protocol.RDP
            };
            password_entry = new Gtk.PasswordEntry () {
                show_peek_icon = true, activates_default = true, placeholder_text = code ? _("Access code") : _("Password")
            };
            remember = new Gtk.CheckButton.with_label (code ? _("Remember the code") : _("Remember the password"));

            var box = new Gtk.Box (Gtk.Orientation.VERTICAL, 6) { width_request = 360 };
            box.append (title);
            if (who != null) {
                box.append (who);
            }
            box.append (user_entry);
            box.append (password_entry);
            box.append (domain_entry);
            box.append (remember);
            get_content_area ().append (box);

            add_button (_("Cancel"), Gtk.ResponseType.CANCEL);
            var connect_button = add_button (_("Connect"), Gtk.ResponseType.ACCEPT);
            connect_button.add_css_class (Granite.CssClass.SUGGESTED);
            set_default_response (Gtk.ResponseType.ACCEPT);

            response.connect ((id) => {
                if (id == Gtk.ResponseType.ACCEPT) {
                    var name = who != null ? users[who.selected] : user_entry.text;
                    answered (name, domain_entry.text, password_entry.text, remember.active);
                } else {
                    cancelled ();
                }
                destroy ();
            });
            if (user != "" || code || who != null) {
                password_entry.grab_focus ();
            }
        }
    }

    public class AddDialog : Granite.Dialog {
        public signal void added (Device device);

        public AddDialog (Gtk.Window parent) {
            Object (transient_for: parent, modal: true);

            var title = new Granite.HeaderLabel (_("Add a Computer")) {
                secondary_text = _("An address or name, with a port if it is not the usual one.")
            };
            var address = new Gtk.Entry () { activates_default = true, placeholder_text = "desktop.example:5901" };
            var name = new Gtk.Entry () { activates_default = true, placeholder_text = _("Name (optional)") };
            var protocol = new Gtk.DropDown.from_strings ({ Protocol.RDP.label (), Protocol.VNC.label (),
                                                           Protocol.STREAM.label () });

            var box = new Gtk.Box (Gtk.Orientation.VERTICAL, 6) { width_request = 360 };
            box.append (title);
            box.append (address);
            box.append (protocol);
            box.append (name);
            get_content_area ().append (box);

            add_button (_("Cancel"), Gtk.ResponseType.CANCEL);
            var add = add_button (_("Add"), Gtk.ResponseType.ACCEPT);
            add.add_css_class (Granite.CssClass.SUGGESTED);
            set_default_response (Gtk.ResponseType.ACCEPT);
            add.sensitive = false;

            address.changed.connect (() => {
                add.sensitive = parse_address (address.text, Protocol.RDP) != null;
            });

            response.connect ((id) => {
                if (id == Gtk.ResponseType.ACCEPT) {
                    var device = parse_address (address.text,
                                                protocol.selected == 2 ? Protocol.STREAM
                                                : protocol.selected == 1 ? Protocol.VNC : Protocol.RDP);
                    if (device == null) {
                        return;
                    }
                    if (name.text.strip () != "") {
                        device.name = name.text.strip ();
                    }
                    added (device);
                }
                destroy ();
            });
        }
    }
}
