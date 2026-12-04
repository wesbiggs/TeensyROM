TeensyTLS for TeensyROM+
========================

TeensyTLS brings the secure web (HTTPS and TLS) to the C64. It is an extension
host: a program that installs into the TR+'s extension slot, beside the normal
firmware. It has two parts:

- WebGet, from a .www file, downloads files from the web straight to the SD
  card, over HTTP or HTTPS, with its progress on the C64 screen.
- A SwiftLink modem that can dial secure connections, for C64 programs
  launched from a .tls file, including a terminal and a text-only web
  browser: see "The modem" below.

It needs a TeensyROM+ (Fab 0.4) with Ethernet, running the firmware this
release was built against or a later one with the same extension ABI. It does
not run on the original TeensyROM.


Installing
----------

1. Copy everything in this folder to the root of the SD card. The VMS folder
   goes at the card's root, as /VMS/WWW, and the TeensyTLS folder, with the
   web browser's home page, as /TeensyTLS/html.
2. In the TR menu, select TeensyROM+_<version>_TeensyTLS.TRH. The board
   installs it and reboots. This replaces any extension host installed
   before, such as the stock VM host.

To remove it, use Settings, then Installed Extensions, in the TR menu.

Set up Ethernet in the TR settings first (DHCP or a static address, with a
working gateway and DNS server): TeensyTLS uses the same settings.


WebGet: downloading files
-------------------------

Select any .www file in the TR menu. WebGet downloads every URL in it, then
shows a ">" prompt where you can type more URLs. Everything is saved in the
folder the .www file is in.

  "TeensyTLS Downloader.www" is an empty list, so it opens straight to the
  prompt.

At the prompt:

  RETURN       download the URL typed
  DEL          delete the last character
  SHIFT+CLR    clear the line
  RUN/STOP     leave and return to the TR menu (also works mid-download)
  RESTORE      redraws the screen

The C64 keyboard has no underscore: type it with the left-arrow key.


.www files
----------

A plain text file, one URL per line:

  # Games for the weekend
  https://github.com/someone/somegame/releases/download/v1.0/somegame.d64
  http://example.com/files/demo.prg

Blank lines and lines starting with # are skipped. Each file takes the name
the server gives it, or else the last part of the URL it finally came from, so
a link that redirects, such as https://csdb.dk/release/download.php?id=328137,
is saved under the name it redirects to (OutRun-PETSCII.zip). A download with
no file name of its own (one ending in "/", for example) is saved as
download.bin, or download1.bin, download2.bin and so on when that name is
taken. A file of the same name is replaced.

Redirects are followed, so a GitHub release link works as given. A download
that starts on https:// is never redirected to plain http://.

Results go in <list>.log beside the list, one line per URL:

  $<code> <value> <milliseconds> <url>

with these codes (value 0 means none):

  $00  saved; value is the number of bytes
  $03  not a URL WebGet understands
  $09  could not connect; value is the milliseconds it took
  $0A  the secure connection could not be set up; value is the mbedTLS error
  $0B  the secure connection failed; value is the mbedTLS error
  $0C  the site's certificate was not trusted
  $0D  the request could not be sent
  $0E  the server's response was not understood
  $0F  the server refused; value is the HTTP status, such as 404
  $10  the file could not be written to the SD card
  $11  the server stopped sending for 20 seconds
  $12  the download was cut short; value is the bytes that arrived
  $13  the finished file could not be renamed
  $14  a redirect was refused or there were too many
  $15  the name could not be looked up; value is the milliseconds it took

When you leave, the TR menu shows "extension host returned ($50/...)" with the
number of files saved, or the code that stopped WebGet from starting.


The modem
---------

Select a .tls file in the TR menu and TeensyTLS starts the C64 with a SwiftLink
at $DE00 (the same emulation as the TR's own "Swift-Turbo/Modem" Special IO),
then loads and runs the program in it. A .tls file is an ordinary .prg file,
renamed: rename a terminal program's .prg to .tls to run it this way.

  basic.tls    is empty: the C64 goes to BASIC with the modem there, for a
               program you load from a real disk drive
  "TeensyTLS Terminal.tls"
               a simple terminal for trying the modem: 38400, 115200 or
               230400 baud, F1 types "atdt https://", F3 switches between
               ASCII and PETSCII, F7 goes back to BASIC
  "TeensyTLS Web Browser.tls"
               a text-only web browser: see "The web browser" below

A program that loads at $0801 (most BASIC and SYS-started programs) is RUN for
you. One that loads elsewhere is loaded and left at READY, for you to start
with SYS. A .tls file must load between $0400 and $CFFF. A C128 starts in C64
mode. The TR button leaves the modem and returns to the TR menu.

The modem answers the TR's usual AT commands (AT? lists them), with these
dial strings added:

  ATDT https://<host>/<path>   fetch one page or file, read-only: CONNECT,
  ATDT http://<host>/<path>    then what the server sent, then NO CARRIER.
                               Redirects are followed as in a .www list.
                               Anything typed while connected is ignored,
                               but +++ still hangs up.
  ATDT https+tr://<host>/<path>
  ATDT http+tr://<host>/<path> the same fetch, with the page cut down to
                               what a text browser uses: scripts, styles,
                               comments and the like go, an image becomes
                               its alt text, and only the tags the web
                               browser acts on are kept, with no attribute
                               but a link's href and a form's action and
                               fields. A page is often a tenth
                               of its size or less. A file that is not text
                               (its Content-Type is not text/ or XHTML) is
                               saved to the SD card instead, in the folder
                               the .tls file is in and named as a .www download
                               would be, but numbered (name1.zip,
                               name2.zip...) rather than replacing a file;
                               what the C64 gets is a short page saying
                               where and the size expected, then its size
                               once it is all there, or why it was not kept.
  ATDT file:///<path>          a file on the SD card, as a fetch is: CONNECT,
                               the file, NO CARRIER. Spaces and other
                               characters can be written as %20 and so on.
  ATDT file+tr:///<path>       the same, as the web browser wants it: a page
                               (.htm, .html) cut down as https+tr:// cuts
                               it, a text file (.txt, .md, .nfo and the
                               like) as text with its line breaks kept, a
                               folder as a page of links, folders first,
                               and any other file as a short page with its
                               size. Only the SD card can be read: this
                               host has no USB drive support.
  ATDT file+tr:///rewrite?t=<template>&q=<text>
                               the rewrite: fetches the template, a URL
                               (https://, http:// or file:///) with %s where
                               the text goes, the text URL-encoded in its
                               place. The web browser's search forms send
                               this; see "Forms" below.
  ATDT tls://<host>:<port>     a secure connection both ways, as ATDT
                               <host>:<port> is a plain one (port 443 if
                               none is given)

Upper and lower case typed in a URL are kept. A fetch that fails says why
before NO ANSWER, with the code from the list above (such as $0C for an
untrusted certificate, or $0F and the HTTP status for a refusal). A fetch
whose data stops short of the end ends with "*cut short*" before NO CARRIER.
The same ca.pem decides which secure sites are trusted.

ATBROWSE is not available here: TeensyTLS's modem has no web browser.
"TeensyTLS Web Browser.tls" is one that runs on the C64 instead.

When a .tls file cannot start, the TR menu shows one of these after $50/:

  $18  the .tls file: value 0 if it could not be read, holds only a load
       address, or is larger than $0400-$CFFF; otherwise its load
       address, from which it does not fit in $0400-$CFFF
  $19  starting the C64: value 0 if the start cartridge never ran, 1 if BASIC
       never came up, 2 if loading the program failed

A file:// dial that fails says why before NO ANSWER, with this code:

  $1A  value 0 if nothing on the card has that path, 1 if the path is not
       one the card can take, 2 if a rewrite's template is missing or is
       not a URL the modem fetches, or the URL it makes is too long


The web browser
---------------

"TeensyTLS Web Browser.tls" starts on its home page, /TeensyTLS/html/index.html
on the SD card, with searches and text-friendly sites to start from. Edit it,
or put pages of your own beside it. Without it, the browser asks for a URL.

The browser fetches a page through the modem and shows it as text: its title, then the text of its body, wrapped at word breaks. It dials
https+tr:// for a https:// URL (http+tr:// for http://), so the modem sends
the page already
cut down to text and links, often a tenth of its size; the URL is still
shown and typed as https://, and file:// URLs read the SD card through
file+tr://. Paragraphs, headings and lists start new
paragraphs, and <br>, <div> and list items new lines. Letters outside ASCII
show as "?", except common punctuation such as curly quotes and dashes.

Links show in cyan, and the one chosen in reverse, all of it when it runs
over more than one line. Two links side by side always show with a space
between them.

  url:         type a URL (https:// is filled in) and RETURN; CRSR up and
               down step through the last ten URLs, to go to or change
  SPACE        next screen of the page (any key not listed here does too)
  B            the screen before, as it was shown (six screens are kept,
               the one the page is at among them);
               SPACE steps forward again to the screen the page is at
  CRSR keys    choose the next or the last link on the screen
  RETURN       follow the link chosen
  R            reload the page
  left arrow   back to the URL before, reloading it (the last ten are kept)
  H            the home page
  Q            skip the rest of the page, straight to its links
  /            type a new URL
  ?            a page of these keys, until any key
  RUN/STOP     stop the page or download coming, keeping what is shown

While a page loads, the bottom row says so ("Loading...", or "Stopping the
page..." while a hang-up takes its two seconds).

A new screen takes a key only once every key is let go, so a SPACE held or
bouncing does not skip the screen after it. A link, R, left arrow or /
chosen while the page is still coming hangs it up first (+++), which takes
the modem about two seconds.

After the page's last screen comes the list of its links, up to 200, one a
row as its number and text. The cursor keys choose one, scrolling past the
top or bottom of the screen, SPACE shows the next screen of them, RETURN
follows the one chosen, and 0-9 follow the first ten. Q stops showing the
page but reads on to its end, or until the list is full, then hangs up.
Links to other parts of the same page, links that are not http://, https://
or file:// (mailto:, for example) and URLs over 119 characters, the most the
modem's command line holds beside "+tr", are not links here. A link with no
text, such as an image's, shows as "-".

A link to a file that is not a page (a .zip, .d64 or .prg, an image) saves
it to the SD card, in the folder the browser's .tls file is in (the card's
root if it was copied there as above), under the name the server gives it or
else the last part of the URL it finally came from, as a .www list names a
file, with a number added (game1.d64, game2.d64...) if a file already has
that name: nothing on the card is replaced. The screen says "Saving to
/game1.d64" with the size expected, if the server gave one, then "Saved" once
it is all there.
RUN/STOP stops it, as do the TR button and a download cut short, and then
nothing of it is kept.

A fetch that fails shows the modem's reason, as in "The modem" above.


Forms
-----

A page's form shows its first text field as a cyan link, [the field's
placeholder or name]. Choose it and RETURN, type the text, and RETURN sends
the form, as a GET to the form's action, with its hidden fields and the text
(RUN/STOP leaves it unsent). The text can be as long as the URL line has
room for. Other fields (checkboxes, menus, a second text field) are not
shown, and a form that must be POSTed does not work.

The home page's searches are such forms. Each sends a hidden "t", a URL with
%s where the text goes, and the text as "q", to file:///rewrite, which goes
to that URL. A search of your own is one more form:

  <form action="file:///rewrite">
  <input type="hidden" name="t" value="https://csdb.dk/search/?seinsel=all&amp;search=%s">
  <input type="text" name="q" placeholder="CSDb">
  </form>

The URL the form makes, "file:///rewrite?t=" and all, must fit the 119
characters of the URL line; so must the URL the rewrite makes from it, for
its relative links to work.


Secure sites
------------

VMS/WWW/ca.pem holds the root certificates TeensyTLS trusts: Let's Encrypt,
Sectigo, GlobalSign, GoDaddy, DigiCert, Google Trust Services and Amazon,
which between them cover most websites. A site signed by anyone else fails with
$0C. The file is ordinary PEM text and can be extended, up to 64 KB, with RSA
(up to 4096-bit) and ECDSA (up to P-384) roots.

TeensyTLS speaks TLS 1.2 and does not check certificate dates.
