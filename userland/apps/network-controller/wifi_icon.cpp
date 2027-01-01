/* SPDX-License-Identifier: Apache-2.0 */
#include "wifi_icon.h"
#include <stdio.h>

namespace nc {
void draw_wifi_icon(Display *display, Window window, WifiLinkState state, int signal_dbm) {
  XWindowAttributes attributes{};
  if (!display || !window || !XGetWindowAttributes(display, window, &attributes)) return;
  const char *title = "Wi-Fi status unknown";
  char signal_title[64];
  if (state == WifiLinkState::Wired) title = "Wired network connected";
  else if (state == WifiLinkState::Connected) {
    if (signal_dbm == unknown_signal_dbm) title = "Wi-Fi connected";
    else {
      snprintf(signal_title, sizeof(signal_title), "Wi-Fi connected (%d dBm)", signal_dbm);
      title = signal_title;
    }
  }
  else if (state == WifiLinkState::Connecting) title = "Wi-Fi connecting";
  else if (state == WifiLinkState::Disconnected) title = "Wi-Fi disconnected";
  else if (state == WifiLinkState::Unavailable) title = "No Wi-Fi adapter";
  XStoreName(display, window, title);
  GC gc = XCreateGC(display, window, 0, nullptr);
  if (!gc) return;
  int x = attributes.width / 2, y = attributes.height / 2 + 7;
  XSetForeground(display, gc, 0xe8edf2);
  XFillRectangle(display, window, gc, 0, 0, attributes.width, attributes.height);
  if (state == WifiLinkState::Wired) {
    const int left = x - 8, top = attributes.height / 2 - 7;
    XSetLineAttributes(display, gc, 2, LineSolid, CapRound, JoinRound);
    XSetForeground(display, gc, 0x1684c5);
    XDrawRectangle(display, window, gc, left, top, 16, 10);
    XDrawLine(display, window, gc, x, top + 10, x, top + 15);
    XDrawLine(display, window, gc, x - 4, top + 15, x + 4, top + 15);
    XSetForeground(display, gc, 0x249447);
    XFillArc(display, window, gc, left + 11, top + 2, 4, 4, 0, 360 * 64);
  } else if (state == WifiLinkState::Unavailable) {
    int device_x = (attributes.width - 15) / 2;
    int device_y = (attributes.height - 11) / 2;
    XSetForeground(display, gc, 0x77818a);
    XSetLineAttributes(display, gc, 2, LineSolid, CapRound, JoinRound);
    XDrawRectangle(display, window, gc, device_x, device_y, 11, 9);
    XDrawLine(display, window, gc, device_x + 12, device_y + 2, device_x + 14, device_y + 2);
    XDrawLine(display, window, gc, device_x + 12, device_y + 7, device_x + 14, device_y + 7);
    XSetForeground(display, gc, 0xc83d42);
    XSetLineAttributes(display, gc, 2, LineSolid, CapRound, JoinRound);
    XDrawLine(display, window, gc, device_x + 3, device_y + 2, device_x + 8, device_y + 7);
    XDrawLine(display, window, gc, device_x + 3, device_y + 7, device_x + 8, device_y + 2);
  } else {
    unsigned long signal_color = state == WifiLinkState::Disconnected ||
        state == WifiLinkState::Unknown ? 0x77818a : 0x1684c5;
    XSetForeground(display, gc, signal_color);
    XSetLineAttributes(display, gc, 2, LineSolid, CapRound, JoinRound);
    const int radii[] = {6, 11, 16};
    int active = state == WifiLinkState::Connected ? signal_arcs(signal_dbm) : 3;
    for (int i = 0; i < 3; ++i) {
      int radius = radii[i];
      XSetForeground(display, gc, i < active ? signal_color : 0xa8b6c3);
      XDrawArc(display, window, gc, x - radius, y - radius, radius * 2, radius * 2, 45 * 64, 90 * 64);
    }
    XSetForeground(display, gc, signal_color);
    XFillArc(display, window, gc, x - 2, y - 2, 4, 4, 0, 360 * 64);
    if (state == WifiLinkState::Connected && signal_dbm == unknown_signal_dbm) {
      XSetForeground(display, gc, 0x249447);
      XFillArc(display, window, gc, attributes.width - 8, 1, 7, 7, 0, 360 * 64);
    } else if (state == WifiLinkState::Connecting) {
      XSetForeground(display, gc, 0xe3a523);
      XFillArc(display, window, gc, attributes.width - 8, 1, 7, 7, 0, 360 * 64);
    } else if (state == WifiLinkState::Disconnected) {
      XSetForeground(display, gc, 0xc83d42);
      XFillArc(display, window, gc, attributes.width - 9, 0, 9, 9, 0, 360 * 64);
      XSetForeground(display, gc, 0xe8edf2);
      XSetLineAttributes(display, gc, 2, LineSolid, CapRound, JoinRound);
      XDrawLine(display, window, gc, attributes.width - 7, 2, attributes.width - 2, 7);
      XDrawLine(display, window, gc, attributes.width - 7, 7, attributes.width - 2, 2);
    }
  }
  XFreeGC(display, gc);
  XFlush(display);
}
}
