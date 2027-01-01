#!/usr/bin/python
# SPDX-License-Identifier: Apache-2.0
import gettext
import os
import signal
import subprocess
import sys
import threading
from pathlib import Path

import gi

gi.require_version("Gdk", "3.0")
gi.require_version("Gtk", "3.0")
from gi.repository import Gdk, GLib, Gtk

APP_ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(APP_ROOT / "python"))
from session import Session, interfaces

_ = gettext.translation("reliefremote", fallback=True).gettext
WEB_ROOT = APP_ROOT / "web"


class Window(Gtk.Window):
    def __init__(self):
        super().__init__(title="ReliefRemote")
        self.set_icon_name("reliefos-reliefremote")
        self.session = None
        self.starting = False
        self.closing = False
        self.set_default_size(530, -1)
        self.set_resizable(False)
        self.set_border_width(22)

        content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.add(content)
        title = Gtk.Label(xalign=0)
        title.set_markup("<span size='x-large' weight='bold'>ReliefRemote</span>")
        content.pack_start(title, False, False, 0)
        content.pack_start(self.label(
            _("Control this X11 desktop from a browser on your local network.")), False, False, 0)

        row = Gtk.Box(spacing=8)
        self.networks = Gtk.ComboBoxText()
        row.pack_start(self.networks, True, True, 0)
        self.refresh = Gtk.Button(label=_("Refresh networks"))
        self.refresh.connect("clicked", self.load_networks)
        row.pack_start(self.refresh, False, False, 0)
        content.pack_start(row, False, False, 0)

        self.status = self.label("")
        content.pack_start(self.status, False, False, 0)
        self.details = Gtk.Grid(column_spacing=12, row_spacing=8, hexpand=True)
        self.details.set_no_show_all(True)
        self.values = []
        for index, key in enumerate((_("Browser address"), _("Username"), _("Session password"),
                                     _("Certificate SHA-256"))):
            self.details.attach(self.label(key), 0, index, 1, 1)
            value = Gtk.Entry(editable=False, hexpand=True)
            self.values.append(value)
            self.details.attach(value, 1, index, 1, 1)
        password = self.values[2]
        password.set_visibility(False)
        password.set_icon_from_icon_name(Gtk.EntryIconPosition.SECONDARY, "view-reveal-symbolic")
        password.set_icon_tooltip_text(Gtk.EntryIconPosition.SECONDARY, _("Show or hide the session password"))
        password.connect("icon-press", lambda entry, *_: entry.set_visibility(not entry.get_visibility()))
        content.pack_start(self.details, False, False, 0)
        self.note = self.label(
            _("Use a trusted local network. The browser may ask you to verify the session certificate. "
              "Anyone with the password can use the desktop until you stop sharing."))
        content.pack_start(self.note, False, False, 0)

        actions = Gtk.ButtonBox(orientation=Gtk.Orientation.HORIZONTAL)
        actions.set_layout(Gtk.ButtonBoxStyle.END)
        actions.set_spacing(8)
        close = Gtk.Button(label=_("Close"))
        close.connect("clicked", lambda *_: self.close())
        self.toggle = Gtk.Button(label=_("Start sharing"))
        self.toggle.connect("clicked", self.toggle_sharing)
        actions.add(close)
        actions.add(self.toggle)
        content.pack_start(actions, False, False, 0)
        self.connect("delete-event", self.on_close)
        self.connect("destroy", Gtk.main_quit)

        display = Gdk.Display.get_default()
        self.allowed = (os.geteuid() != 0 and display is not None
                        and display.__gtype__.name == "GdkX11Display"
                        and os.environ.get("XDG_SESSION_TYPE", "x11") == "x11"
                        and os.environ.get("DISPLAY", "").startswith(":"))
        self.load_networks()
        GLib.timeout_add(500, self.check_session)

    @staticmethod
    def label(text):
        label = Gtk.Label(label=text, xalign=0)
        label.set_line_wrap(True)
        return label

    def load_networks(self, *_args):
        old = self.networks.get_active_id()
        self.networks.remove_all()
        if not self.allowed:
            self.status.set_text(_("Open ReliefRemote as a regular user in a local X11 session."))
            self.refresh.set_sensitive(False)
            self.toggle.set_sensitive(False)
            return
        try:
            options = interfaces()
        except (OSError, ValueError, subprocess.SubprocessError):
            options = []
        for name, ip in options:
            self.networks.append(ip, f"{name}   {ip}")
        if not old or not self.networks.set_active_id(old):
            self.networks.set_active(0)
        self.toggle.set_sensitive(bool(options))
        self.status.set_text(_("Sharing is off.") if options else _("No active IPv4 network."))
        self.details.hide()

    def toggle_sharing(self, *_args):
        if self.session:
            self.stop_sharing()
            return
        address = self.networks.get_active_id()
        if not address:
            return
        self.starting = True
        self.toggle.set_sensitive(False)
        self.networks.set_sensitive(False)
        self.refresh.set_sensitive(False)
        self.status.set_text(_("Starting sharing…"))

        def start():
            try:
                session = Session(address, WEB_ROOT)
            except (OSError, RuntimeError, ValueError, subprocess.SubprocessError):
                session = None
            GLib.idle_add(self.started, session)

        threading.Thread(target=start, daemon=True).start()

    def started(self, session):
        self.starting = False
        self.session = session
        if self.closing:
            self.close()
            return
        if session is None:
            self.stop_sharing(_("Could not start desktop sharing. Check the network and X11 session."))
            return
        for widget, value in zip(self.values, (session.url, "relief", session.password,
                                              session.fingerprint)):
            widget.set_text(value)
        self.details.set_no_show_all(False)
        self.details.show_all()
        self.status.set_text(_("Sharing is active."))
        self.toggle.set_label(_("Stop sharing"))
        self.toggle.set_sensitive(True)

    def stop_sharing(self, message=None):
        if self.session:
            self.session.close()
            self.session = None
        for widget in self.values:
            widget.set_text("")
        self.values[2].set_visibility(False)
        self.details.hide()
        self.details.set_no_show_all(True)
        self.networks.set_sensitive(True)
        self.refresh.set_sensitive(True)
        self.toggle.set_label(_("Start sharing"))
        self.load_networks()
        if message:
            self.status.set_text(message)

    def check_session(self):
        if self.session and not self.session.active():
            self.stop_sharing(_("The X11 sharing session ended."))
        return GLib.SOURCE_CONTINUE

    def on_close(self, *_):
        self.closing = True
        if self.starting:
            return True
        if self.session:
            self.session.close()
            self.session = None
        return False


def main():
    GLib.set_prgname("reliefremote")
    window = Window()
    window.show_all()
    window.details.hide()
    for signal_number in (signal.SIGINT, signal.SIGTERM):
        GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal_number, window.close)
    Gtk.main()


if __name__ == "__main__":
    main()
