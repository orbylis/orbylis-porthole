/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Orbylis Desktop
 *
 * A VNC server for the window test: ADDRESS PORT [PASSWORD]. Shows four colours and prints what it is sent.
 */

#include <arpa/inet.h>
#include <rfb/rfb.h>
#include <stdio.h>
#include <stdlib.h>

static void
on_key (rfbBool down, rfbKeySym key, rfbClientPtr client)
{
  if (down)
    printf ("key %x\n", (unsigned) key);
}

static void
on_pointer (int mask, int x, int y, rfbClientPtr client)
{
  printf ("pointer %d %d %d\n", mask, x, y);
}

static void
on_cut_text (char *text, int length, rfbClientPtr client)
{
  printf ("clipboard %.*s\n", length, text);
}

int
main (int argc, char **argv)
{
  static char *passwords[2];
  rfbScreenInfoPtr screen;

  if (argc < 3)
    return 2;
  setvbuf (stdout, NULL, _IOLBF, 0);
  screen = rfbGetScreen (NULL, NULL, 640, 480, 8, 3, 4);
  screen->port = screen->ipv6port = atoi (argv[2]);
  screen->listenInterface = inet_addr (argv[1]);
  screen->listen6Interface = (char *) "::1";
  screen->frameBuffer = malloc (640 * 480 * 4);
  for (int y = 0; y < 480; y++)
    for (int x = 0; x < 640; x++)
      {
        unsigned char *pixel = (unsigned char *) screen->frameBuffer + (y * 640 + x) * 4;

        pixel[0] = x < 320 ? 255 : 0;
        pixel[1] = y < 240 ? 255 : 0;
        pixel[2] = x >= 320 ? 255 : 0;
        pixel[3] = 0;
      }
  if (argc > 3)
    {
      passwords[0] = argv[3];
      screen->authPasswdData = passwords;
      screen->passwordCheck = rfbCheckPasswordByList;
    }
  screen->kbdAddEvent = on_key;
  screen->ptrAddEvent = on_pointer;
  screen->setXCutText = on_cut_text;
  rfbInitServer (screen);
  printf ("ready\n");
  rfbRunEventLoop (screen, -1, FALSE);
  return 0;
}
