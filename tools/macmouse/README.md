# TRMouse

A small Mac app that captures the Mac's mouse inside a C64-shaped window and sends it to a
TeensyROM with the remote protocol's [Mouse Input](../../docs/ControlComms.md#mouse-input)
command, over USB serial or the TCP listener. Software with a TeensyROM mouse driver (GEOS,
Minesweeper, the USB Mouse Test) then sees the Mac's mouse as a USB mouse in the TR's port; on a
TR+ with the light pen firmware, touch mode is a touch screen.

## Build

Needs Xcode or its command line tools (`xcode-select --install`).

    tools/macmouse/build.sh

## Run

    tools/macmouse/TRMouse                         # the first /dev/cu.usbmodem* port
    tools/macmouse/TRMouse --port /dev/cu.usbmodem2101
    tools/macmouse/TRMouse --tcp 192.168.1.50      # port 2112, or HOST:PORT
    tools/macmouse/TRMouse --divider 4 --touch

Close any other program holding the serial port first.

* **Mouse mode** (`M`): click in the window to capture the mouse. Movement, the left, right and
  middle buttons and the wheel go to the C64; the pointer moves across the C64's screen as the Mac's
  would move across the window. **Esc**, or switching to another app, lets the mouse go. The first
  click only captures. `--divider` should match the Settings menu's USB mouse divider (4 unless
  changed) for that speed.
* **Touch mode** (`T`): the window stands for the C64's visible frame, borders included. Holding
  the left button is a finger on the screen, at the pointer. On a TR+ with the light pen firmware
  it is a touch screen under any Special IO: it holds the USB Light Pen down, sets the touch
  registers, taps the TR menu, and a drag up from the bottom edge returns to the TR menu. Elsewhere
  it moves the mouse pointer as a trackpad does.

Movement adds up while a command is on its way, so the C64 sees the sum; a press and its release
are each sent, and held at least 60 mS, so a quick click still reaches a driver that reads its
buttons once a frame.

The window's last line is the board's last answer: `OK`, or the reason it refused, such as
`No USB mouse under this Special IO` at the TR menu in mouse mode.
