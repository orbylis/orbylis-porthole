# Porthole

Control other computers from Orbylis Desktop (`org.orbylis.Porthole`).

## What works
- **RDP** (FreeRDP 3): the picture, keyboard, mouse, text clipboard, sound, a remote desktop that follows the window's
  size, and a question before trusting a certificate it has not seen.
- **VNC** (libvncclient): the picture, keyboard, mouse, text clipboard and passwords.
- **High Quality** (computers running [TailRemote](https://github.com/LewisOrton/tailremote)): hardware-decoded video
  over WebRTC with Opus sound, keyboard, mouse, text clipboard, a choice of screen, and statistics
  (Ctrl+Alt+S). H.265 is offered where something here decodes it, else H.264. On the tailnet it needs no sign-in; a
  computer in TailRemote's LAN / VPN mode asks for its access code.
- **Orbylis computers** ([orbylis-porthole-host](../orbylis-porthole-host), Remote Control in Settings, Sharing): the
  same video, AV1 where both ends can, on a virtual screen made to the window's size and scale. Paired computers connect
  with no sign-in; others pick a person and type their password. **HDR:** if the screen here is in HDR, the picture is
  sent in 10 bits (BT.2020, PQ) over AV1 or H.265 and shown as HDR; the other screen is switched to HDR for the visit.
- **Finding computers:** those on your tailnet that answer as RDP, VNC or TailRemote, plus any added by address.
  `rdp://` and `vnc://` links open too.
- Passwords are kept in the Secret portal; computers you added are in `~/.config/porthole/computers.json`.

- **Commands** for agents and scripts: see below.

HDR has not been looked at on an HDR screen, only measured.

## Commands
`flatpak run org.orbylis.Porthole <command>` asks the app (starting it if need be) and prints JSON.

| Command | Does |
|---|---|
| `list` | computers that can be connected to |
| `status` | whether agents are allowed, and what is connected |
| `connect NAME\|ADDRESS\|URL [--protocol rdp\|vnc\|stream]` | opens the connection and waits for the picture |
| `screenshot` | saves the picture as `$XDG_RUNTIME_DIR/app/org.orbylis.Porthole/screenshot.png` |
| `click X Y [--button left\|right\|middle] [--double]`, `move X Y`, `scroll X Y STEPS` | the pointer, in the screenshot's pixels |
| `type TEXT`, `key COMBINATION` | the keyboard (`key ctrl+shift+t`) |
| `disconnect` | closes the connection |

A failed command prints `{"error":{"code":…,"message":…}}` on stderr. Exit status: 0 done, 1 `failed`, 2 `usage`,
3 `agents_off`, 4 `not_connected`, 5 `not_found`, 6 `needs_person`.

`list` and `status` always work. Everything else needs **Let Agents Control Computers**, in the window's menu; while
an agent is at work the window says so and offers Stop. Passwords and new certificates are never taken from a command:
a person answers those in the window (`needs_person`). The switch records consent; it is not a security boundary,
since a program that can already write this account's files or talk to the app on its message bus can get around it.

`type` sends characters. A Linux computer may drop those its keyboard layout cannot produce (accented letters on a US
layout); look at a screenshot after typing.

## Build and test
`./build.sh` builds in the Orbylis SDK and runs the tests. It expects FreeRDP's and libvncserver's Fedora packages
unpacked in `../.build/porthole-deps/root`.

The window test (`tests/WindowTest.vala`) runs the app itself against a small VNC server and stand-ins for Tailscale,
pairing and an Orbylis host on a private bus. It needs a display, and skips itself on a Wayland desktop unless
`PORTHOLE_WINDOW_TEST` is set. CI (`.github/workflows/test.yml`) runs it under Xvfb and requires half of the Vala lines
to have run.

The RDP test is skipped unless a server is named: set `PORTHOLE_RDP_TEST_PORT`, `PORTHOLE_RDP_TEST_USER` and
`PORTHOLE_RDP_TEST_PASSWORD_FILE` (it connects to 127.0.0.1).

The video test is skipped unless a TailRemote host in LAN / VPN mode is named, on 127.0.0.1: set
`PORTHOLE_STREAM_TEST_PORT` and `PORTHOLE_STREAM_TEST_CODE_FILE`. `tests/stream-test.c` can also act on that computer
and save its picture (`--shot`).

`./build-flatpak.sh` builds the Flatpak without installing it, from the same packages in `../.build/porthole-deps/rpms`.
The Store's build fetches them itself (flatpak-remote, `apps/rpm-bundles/org.orbylis.Porthole.*`).
