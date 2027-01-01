/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 */

namespace Porthole.Secrets {
    private Secret.Schema schema () {
        return new Secret.Schema ("org.orbylis.Porthole.Password", Secret.SchemaFlags.NONE,
                                  "connection", Secret.SchemaAttributeType.STRING);
    }

    public async string? lookup (string connection) {
        try {
            return yield Secret.password_lookup (schema (), null, "connection", connection);
        } catch (Error e) {
            debug ("%s", e.message);
            return null;
        }
    }

    public async void save (string connection, string password) {
        try {
            yield Secret.password_store (schema (), Secret.COLLECTION_DEFAULT,
                                         _("Remote computer %s").printf (connection), password, null,
                                         "connection", connection);
        } catch (Error e) {
            warning ("Could not save the password: %s", e.message);
        }
    }

    public async void forget (string connection) {
        try {
            yield Secret.password_clear (schema (), null, "connection", connection);
        } catch (Error e) {
            debug ("%s", e.message);
        }
    }
}
