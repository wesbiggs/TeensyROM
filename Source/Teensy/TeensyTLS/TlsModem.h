// SPDX-License-Identifier: MIT
//
// The modem: picking a .tls file runs this host as a SwiftLink, so C64
// programs can reach the network through it, TLS included.
//
// A .tls file is a .prg renamed. The host starts the C64 through BootStub
// below, which turns the cartridge off and runs the KERNAL's reset, so a C128
// comes up in C64 mode. Once BASIC is at READY it DMAs the program in, and for
// one that loads at $0801 types RUN. An empty .tls loads nothing: BASIC with
// the modem, for a program loaded from a real drive.
//
// The SwiftLink is the main image's own, IOH_Swiftlink.c and its Swift_*.c
// included below unchanged, with the AT commands they answer. What they take
// from the main image this file supplies, `client` among it: a ModemClient,
// which answers EthernetClient's calls on a plain FNET socket or an mbedTLS
// session over one. Their hooks add the dial strings that use TLS:
//
//   ATDT https://<host>[:<port>]/<path>   one GET, read-only: CONNECT, the body,
//   ATDT http://...                       then NO CARRIER. Redirects followed as
//                                         WebGet follows them; a body that ends
//                                         short ends "*cut short*" first.
//   ATDT https+tr://... http+tr://...     the same, the body cut to the text and
//                                         links a C64 browser uses (HtmlStrip.h);
//                                         a body that is no text (TextContent)
//                                         is saved beside the .tls file, named
//                                         as a .www download is but numbered
//                                         rather than replacing a file, and the
//                                         C64 sent a page saying where, or why not
//   ATDT tls://<host>[:<port>]            a TLS session both ways (port 443
//                                         unless given), for a BBS that speaks it
//   ATDT file:///<path>                   a file on the SD card, read-only as a
//   ATDT file+tr:///<path>                fetch is; +tr cuts a page as above,
//                                         shows a text file as text, a folder as
//                                         a page of links and any other file as
//                                         its size (KindOf, in ModemText.h)
//   ATDT file+tr:///rewrite?t=<t>&q=<q>   the rewrite pseudo-CGI: fetches template
//                                         t with q in place of its %s (Rewrite)
//
// A +tr page fetched from anywhere but the URL dialed, after a redirect or a
// rewrite, starts with <base href="..."> naming where it came from, when that
// fits the browser's URL line, so its relative links resolve there.
//
// ATDT <host>:<port> is the stock plain connection. ATBROWSE answers ERROR:
// this host is no web browser, and the browser was written for the main
// image's 320 KiB receive queue, which RAM2 cannot hold beside TLS. This
// queue is 32 KiB, and ModemClient::available() gives it flow control.

static bool ModemMode;

// ---- What the SwiftLink files take from the main image ----------------------

uint8_t nfcState;   // the main image pauses NFC through it; this host has none
#define nfcStateBitPaused 2

#include "ModemText.h"
#include "HtmlStrip.h"

#define ToPETSCII(x) HostToPETSCII(x)

FLASHMEM void FreeDriveDirMenu() {}   // this host lists no directory
inline bool IsDotfile(const char *Name) { return Name[0] == '.'; }   // DriveDirLoad.h's, which is full-build only
bool EthernetInit(void (*MsgOut)(const char *));   // Swift_ATcommands.c calls it before IOH_Swiftlink.c defines it
FLASHMEM void SetRandomSeed() { randomSeed(ARM_DWT_CYCCNT); }
FLASHMEM uint32_t RAM2BytesFree() { return 0; }   // read only by debug prints

// The browser's, which ATBROWSE's refusal leaves unreachable.
FLASHMEM void RemoteLaunch(RegMenuTypes, const char *, bool) {}
class NoDrive : public FS
{
public:
   File open(const char *, uint8_t) override;
   bool exists(const char *) override;
   bool mkdir(const char *) override;
   bool rename(const char *, const char *) override;
   bool remove(const char *) override;
   bool rmdir(const char *) override;
   uint64_t usedSize() override;
   uint64_t totalSize() override;
};
// Out of the class: an inline member cannot take FLASHMEM's section.
FLASHMEM File NoDrive::open(const char *, uint8_t) { return File(); }
FLASHMEM bool NoDrive::exists(const char *) { return false; }
FLASHMEM bool NoDrive::mkdir(const char *) { return false; }
FLASHMEM bool NoDrive::rename(const char *, const char *) { return false; }
FLASHMEM bool NoDrive::remove(const char *) { return false; }
FLASHMEM bool NoDrive::rmdir(const char *) { return false; }
FLASHMEM uint64_t NoDrive::usedSize() { return 0; }
FLASHMEM uint64_t NoDrive::totalSize() { return 0; }
static NoDrive firstPartition;

class ModemClient
{
public:
   bool begin();   // the buffers, on the heap: DTCM has no room for them
   // As EthernetClient answers them, for the SwiftLink files.
   int connect(const char *host, uint16_t port);
   int connect(IPAddress ip, uint16_t port);
   uint8_t connected();
   int available();
   int read();
   int read(uint8_t *buf, size_t size);
   size_t write(const uint8_t *buf, size_t size);
   int availableForWrite();
   void stop();
   void flush() {}
   int printf(const char *format, ...);

   // This host's: `url` fetched (fetch), its HTML cut down (strip), or opened
   // both ways.
   Result dial(Url &url, bool fetch, bool strip, bool announce = false);
   // A file or folder on the card, `path` decoded; announce, if not null, the
   // URL to name in a <base> tag.
   Result dialFile(const char *path, bool strip, const char *announce);

private:
   enum class Kind : uint8_t { Idle, Stream, Fetch };
   Kind kind = Kind::Idle;
   // saving: a +tr fetch whose body is no text, going to TempPath and not to the C64
   bool tls = false, ended = false, strip = false, saving = false;
   // Reading the card instead of a socket: a file as it is (or through
   // HtmlStrip), a text file as HTML, or a folder's listing, folders first.
   enum class Disk : uint8_t { None, Raw, Text, List };
   Disk disk = Disk::None;
   bool cr = false;          // TextToHtml's, between reads
   bool filesPass = false;   // a listing past its folders, onto its files
   bool listPage = false;    // a listing for the browser, rather than as text
   fnet_socket_t sock = nullptr;
   int32_t remaining = -1;   // a fetch's body bytes still to come, -1 with no Content-Length
   uint32_t lastData = 0, saved = 0;
   uint16_t inPos = 0, inLen = 0;
   static constexpr uint16_t InSize = 1024;
   // `in` as received; with strip, inPos and inLen index `out`, what HtmlStrip
   // makes of it, or while saving the messages the C64 is sent instead.
   static constexpr uint16_t BaseMax = sizeof("<base href=\"\">") - 1 + 119;   // browse.a's URLMAX
   static constexpr uint16_t OutSize = 2 * InSize + HtmlStrip::Slack + BaseMax;
   struct Buffers
   {
      mbedtls_ssl_context ssl;
      uint8_t in[InSize];
      uint8_t out[OutSize];
      HtmlStrip html;
      char path[sizeof(Dir) + MaxNameLen + 1];   // where a saved body goes, or the card path read
      File src;   // on the heap, so the global client has no destructor to keep in ITCM
   } *b = nullptr;
   const uint8_t *data() const;
   void filter(uint16_t from, uint16_t at = 0);
   uint16_t baseTag(const char *url);
   void fillDisk();
   void listEntry(const char *name, bool folder, uint64_t size);

   bool open(IPAddress ip, uint16_t port);
   void fill();
   void finish(bool cut);
   Result startSave();
   void saveSome();
   void endSave(const char *why);
   void say(const char *format, ...);
};
ModemClient client;

// The SwiftLink files' buffers go on mbedTLS's heap: this host's own is 16 KiB
// of DTCM.
#define malloc(size) mbedtls_calloc(1, (size))
#define free(ptr) mbedtls_free(ptr)
#define RxQueueNumBlocks 4
FLASHMEM static void KeepTypedKey(uint8_t key);
#define SwiftHostTxKey(key) KeepTypedKey(key)
#define SwiftHostATDecls ATRespCode AT_HostDial(char *); ATRespCode AT_HostBrowse(char *);
#define SwiftHostATCommands "dt", &AT_HostDial, "browse", &AT_HostBrowse,
#define SwiftHostATHelp \
   AddToPETSCIIStrToRxQueueLN(PSTR(" ATDT https://<URL>  Fetch, read-only")); \
   AddToPETSCIIStrToRxQueueLN(PSTR(" ATDT https+tr://<URL>  Fetch as text")); \
   AddToPETSCIIStrToRxQueueLN(PSTR(" ATDT tls://<Host>:<Port>  TLS connect"));
#include "Common/IO_Handlers/IOH_Swiftlink.c"
#undef malloc
#undef free

// ---- The TLS setup, made on the first TLS dial ------------------------------

// On the heap, for DTCM's sake.
struct ModemTls
{
   mbedtls_x509_crt ca;
   mbedtls_ctr_drbg_context drbg;
   mbedtls_ssl_config conf;
};
static ModemTls *Tls;

FLASHMEM static void FreeTls(ModemTls *t)
{
   mbedtls_ssl_config_free(&t->conf);
   mbedtls_ctr_drbg_free(&t->drbg);
   mbedtls_x509_crt_free(&t->ca);
   mbedtls_free(t);
}

// A failure keeps nothing, so a corrected ca.pem is read on the next dial.
FLASHMEM static Result ModemTlsSetup()
{
   if (Tls) return Result{ Done, 0 };
   ModemTls *t = (ModemTls *)mbedtls_calloc(1, sizeof(ModemTls));
   if (!t) return Result{ TlsSetup, 0 };
   mbedtls_x509_crt_init(&t->ca);
   mbedtls_ctr_drbg_init(&t->drbg);
   mbedtls_ssl_config_init(&t->conf);

   char caPath[sizeof(LaunchRecord.root) + sizeof("/ca.pem") - 1];
   snprintf(caPath, sizeof(caPath), "%s/ca.pem", LaunchRecord.root);
   size_t caLen = 0;
   Result r{ Done, 0 };
   int ret = 0;
   unsigned char *caPem = ReadFile(caPath, caLen, 64 * 1024);
   if (!caPem) r = Result{ CaFile, 0 };
   else
   {
      ret = mbedtls_x509_crt_parse(&t->ca, caPem, caLen);
      mbedtls_free(caPem);
      // A positive ret is the number of certificates in the file that did not parse.
      if (ret != 0) r = Result{ CaParse, (uint32_t)(ret < 0 ? -ret : ret) };
   }
   if (r.stage == Done && !TrngInit()) r = Result{ Trng, TRNG_MCTL };
   if (r.stage == Done && (ret = mbedtls_ctr_drbg_seed(&t->drbg, TrngEntropy, nullptr, (const unsigned char *)"TeensyROM", 9)) != 0)
      r = Result{ DrbgSeed, (uint32_t)-ret };
   if (r.stage == Done && (ret = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                                             MBEDTLS_SSL_PRESET_DEFAULT)) != 0)
      r = Result{ TlsSetup, (uint32_t)-ret };
   if (r.stage != Done) { FreeTls(t); return r; }
   mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
   mbedtls_ssl_conf_ca_chain(&t->conf, &t->ca, nullptr);
   mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->drbg);
   Tls = t;
   return r;
}

// NetRecv without the wait: nothing yet is WANT_READ, so a session's reads
// return to the SwiftLink's poll.
FLASHMEM static int RecvNow(void *ctx, unsigned char *buf, size_t len)
{
   fnet_ssize_t got = fnet_socket_recv((fnet_socket_t)ctx, buf, len, 0);
   if (got > 0) return (int)got;
   if (got == 0) return MBEDTLS_ERR_SSL_WANT_READ;
   fnet_socket_state_t state = SS_CLOSED;
   fnet_size_t size = sizeof(state);
   fnet_socket_getopt((fnet_socket_t)ctx, SOL_SOCKET, SO_STATE, &state, &size);
   return state == SS_CLOSING ? 0 : NetReset;
}

// ---- ModemClient --------------------------------------------------------------

FLASHMEM bool ModemClient::begin()
{
   b = (Buffers *)mbedtls_calloc(1, sizeof(Buffers));
   if (!b) return false;
   mbedtls_ssl_init(&b->ssl);
   new (&b->src) File();
   return true;
}

FLASHMEM bool ModemClient::open(IPAddress ip, uint16_t port)
{
   stop();
   sock = TcpConnect(ip, port);
   if (!sock) return false;
   kind = Kind::Stream;
   lastData = millis();
   return true;
}

FLASHMEM int ModemClient::connect(IPAddress ip, uint16_t port) { return open(ip, port); }

FLASHMEM int ModemClient::connect(const char *host, uint16_t port)
{
   IPAddress remote;
   DNSClient dns;
   dns.begin(Ethernet.dnsServerIP());
   if (dns.getHostByName(host, remote) != 1) return 0;
   return open(remote, port);
}

// Up until everything received has reached the C64, so the SwiftLink's NO
// CARRIER comes after the last byte rather than flushing the queue to send it.
FLASHMEM uint8_t ModemClient::connected()
{
   if (kind == Kind::Idle) return 0;
   if (ended && inPos == inLen && RxQueueUsed == 0) { stop(); return 0; }
   return 1;
}

FLASHMEM void ModemClient::finish(bool cut)
{
   ended = true;
   if (cut && kind == Kind::Fetch) AddToPETSCIIStrToRxQueueLN(PSTR("*cut short*"));
}

// One read, never a wait. A fetch with no Content-Length is complete only on
// what WebGet takes as complete: TLS's close_notify, or plain HTTP's FIN.
FLASHMEM void ModemClient::fill()
{
   if (saving) { saveSome(); return; }
   if (disk != Disk::None) { fillDisk(); return; }
   inPos = inLen = 0;
   int got = tls ? mbedtls_ssl_read(&b->ssl, b->in, InSize) : RecvNow(sock, b->in, InSize);
   if (got > 0)
   {
      lastData = millis();
      if (kind == Kind::Fetch && remaining >= 0)
      {
         if (got > remaining) got = remaining;
         remaining -= got;
      }
      inLen = got;
      if (strip) filter(0);
      if (remaining == 0) finish(false);
      return;
   }
   if (got == MBEDTLS_ERR_SSL_WANT_READ || got == MBEDTLS_ERR_SSL_WANT_WRITE)
   {
      if (kind == Kind::Fetch && millis() - lastData > IoTimeoutMs) finish(true);
      return;
   }
   finish(kind == Kind::Fetch && !(remaining < 0 && (tls ? got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY : got == 0)));
}

// The SwiftLink's poll takes all that is available, so this holds back while
// its queue could not take a buffer more: the TCP window closes behind it, and
// the sender waits for the C64.
FLASHMEM int ModemClient::available()
{
   if (inPos < inLen) return inLen - inPos;
   if (kind == Kind::Idle || ended) return 0;
   if (RxQueueSize - RxQueueUsed < (strip ? OutSize : InSize) + 64)   // and room for "*cut short*"
   {
      lastData = millis();   // the wait is the C64's, not the server's
      return 0;
   }
   fill();
   return inLen - inPos;
}

FLASHMEM int ModemClient::read() { return available() ? data()[inPos++] : -1; }

FLASHMEM int ModemClient::read(uint8_t *buf, size_t size)
{
   size_t got = 0;
   while (got < size && available())
   {
      size_t n = min((size_t)(inLen - inPos), size - got);
      memcpy(buf + got, data() + inPos, n);
      inPos += n;
      got += n;
   }
   return got;
}

// Whole or not at all: NetSend waits, and mbedtls_ssl_write must be called
// again with the same data after WANT_WRITE, which the SwiftLink's partial
// writes would not do. A fetch is read-only, so what the C64 sends is dropped.
FLASHMEM size_t ModemClient::write(const uint8_t *buf, size_t size)
{
   if (kind == Kind::Idle || ended) return 0;
   if (kind == Kind::Fetch) return size;
   size_t sent = 0;
   const uint32_t start = millis();
   while (sent < size)
   {
      int ret = tls ? mbedtls_ssl_write(&b->ssl, buf + sent, size - sent) : NetSend(sock, buf + sent, size - sent);
      if ((ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) && millis() - start < IoTimeoutMs) continue;
      if (ret <= 0) { ended = true; break; }
      sent += ret;
   }
   return sent;
}

// The SwiftLink sends at once while this is the socket's whole size.
FLASHMEM int ModemClient::availableForWrite() { return (kind != Kind::Idle && !ended) ? FNET_SOCKET_DEFAULT_SIZE : 0; }

FLASHMEM void ModemClient::stop()
{
   mbedtls_ssl_free(&b->ssl);
   mbedtls_ssl_init(&b->ssl);
   if (sock) fnet_socket_close(sock);
   sock = nullptr;
   if (b->src) b->src.close();
   disk = Disk::None;
   if (saving)   // a hang-up mid-file: nothing of it kept
   {
      Output.close();
      SD.remove(TempPath);
      saving = false;
   }
   kind = Kind::Idle;
   tls = ended = strip = false;
   remaining = -1;
   inPos = inLen = 0;
}

FLASHMEM int ModemClient::printf(const char *format, ...)
{
   char text[512];
   va_list args;
   va_start(args, format);
   int len = vsnprintf(text, sizeof(text), format, args);
   va_end(args);
   if (len < 0) return 0;
   return write((const uint8_t *)text, min((size_t)len, sizeof(text) - 1));
}

#undef FAIL
#define FAIL(s, v) do { stop(); return Result{ (s), (uint32_t)(v) }; } while (0)

// Connected and, for TLS, verified; for a fetch, through its redirects to a
// 200 with the start of its body in `in`. Every failure leaves it stopped.
FLASHMEM const uint8_t *ModemClient::data() const { return strip ? b->out : b->in; }

// in[from, inLen) through HtmlStrip into out, after the `at` bytes already there.
FLASHMEM void ModemClient::filter(uint16_t from, uint16_t at)
{
   inLen = at + b->html.run(b->in + from, inLen - from, b->out + at);
   inPos = 0;
}

// <base href="url"> at the start of out, for a page that did not come from
// the URL the browser dialed; its length, or 0 when the browser could not take
// the URL: longer than its URL line, or holding a quote.
FLASHMEM uint16_t ModemClient::baseTag(const char *url)
{
   const size_t len = strcspn(url, "\"");
   if (url[len] || len > BaseMax - (sizeof("<base href=\"\">") - 1)) return 0;
   const int n = snprintf((char *)b->out, BaseMax + 1, PSTR("<base href=\"%s\">"), url);
   return n > 0 && n <= BaseMax ? n : 0;
}

// The next of a card file or listing into out (in, as read, for a file sent
// as it is). Its end is the fetch's.
FLASHMEM void ModemClient::fillDisk()
{
   inPos = inLen = 0;
   lastData = millis();
   if (disk == Disk::List)
   {
      // A few entries a poll, so +++ and the TR button are still seen.
      while (!ended && inLen < 256)
      {
         File e = b->src.openNextFile();
         if (!e)
         {
            if (filesPass)
            {
               if (listPage) say(PSTR("</p>"));
               finish(false);
               break;
            }
            filesPass = true;
            b->src.rewindDirectory();
            continue;
         }
         const bool folder = e.isDirectory();
         const uint64_t size = e.size();
         char name[MaxNameLen + 1];
         snprintf(name, sizeof(name), "%s", e.name());
         e.close();
         if (!IsDotfile(name) && folder != filesPass) listEntry(name, folder, size);
      }
      return;
   }
   const int got = b->src.read(b->in, disk == Disk::Text ? InSize / 5 : InSize);
   if (got <= 0) { finish(false); return; }
   if (disk == Disk::Text) inLen = TextToHtml(b->in, got, b->out, cr);
   else
   {
      inLen = got;
      if (strip) filter(0);
   }
}

// One entry of a listing: for the browser a link to it, by its path from the
// card's root (b->path, the folder's, ending in "/"), then a folder's "/" or
// a file's size; as text, a line of the same.
FLASHMEM void ModemClient::listEntry(const char *name, bool folder, uint64_t size)
{
   if (!listPage)
   {
      if (folder) say(PSTR("%s/\r\n"), name);
      else say(PSTR("%s %lu\r\n"), name, (unsigned long)size);
      return;
   }
   char href[400], text[160];
   size_t len = 0;
   href[0] = 0;
   const bool linked = UrlEncode(href, sizeof(href), len, b->path, strlen(b->path), PSTR("/")) &&
                       UrlEncode(href, sizeof(href), len, name, strlen(name), PSTR("")) &&
                       (!folder || UrlEncode(href, sizeof(href), len, "/", 1, PSTR("/")));
   HtmlText(text, sizeof(text), name);
   const char *tail = folder ? PSTR("/") : "";
   char sizeText[24] = "";
   if (!folder) snprintf(sizeText, sizeof(sizeText), PSTR(" %lu"), (unsigned long)size);
   if (linked) say(PSTR("<a href=\"file://%s\">%s%s</a>%s<br>"), href, text, tail, sizeText);
   else say(PSTR("%s%s%s<br>"), text, tail, sizeText);
}

FLASHMEM Result ModemClient::dialFile(const char *path, bool cut, const char *announce)
{
   stop();
   if (*path != '/' || strlen(path) + 1 >= sizeof(b->path)) return Result{ LocalFile, 1 };
   strcpy(b->path, path);
   size_t len = strlen(b->path);
   if (len > 1 && b->path[len - 1] == '/') b->path[--len] = 0;   // a folder named as one
   b->src = SD.open(b->path, FILE_READ);
   if (!b->src) return Result{ LocalFile, 0 };
   kind = Kind::Fetch;
   lastData = millis();
   strip = cut;
   inPos = inLen = 0;
   if (cut && announce) inLen = baseTag(announce);

   char title[160];
   const char *name = strrchr(path, '/') + 1;
   if (b->src.isDirectory())
   {
      disk = Disk::List;
      filesPass = false;
      listPage = cut;
      strip = true;   // either way, the listing is made in out
      if (b->path[len - 1] != '/') { b->path[len++] = '/'; b->path[len] = 0; }
      if (!cut) return Result{ Done, 0 };
      HtmlText(title, sizeof(title), b->path);
      say(PSTR("<title>%s</title><p>"), title);
      if (len > 1)   // the folder above, from its path less its last part
      {
         char up[400];
         size_t upLen = 0;
         const char *last = b->path + len - 1;
         while (last > b->path && last[-1] != '/') last--;
         up[0] = 0;
         if (UrlEncode(up, sizeof(up), upLen, b->path, last - b->path, PSTR("/"))) say(PSTR("<a href=\"file://%s\">../</a><br>"), up);
      }
      return Result{ Done, 0 };
   }

   const FileKind type = KindOf(name);
   if (!cut || type == FileKind::Page)
   {
      disk = Disk::Raw;
      if (cut) b->html.reset();
      return Result{ Done, 0 };
   }
   HtmlText(title, sizeof(title), name);
   if (type == FileKind::Text)
   {
      disk = Disk::Text;
      cr = false;
      say(PSTR("<title>%s</title>"), title);
      return Result{ Done, 0 };
   }
   // Nothing the browser can show: what it is, and the way back to its folder.
   say(PSTR("<title>%s</title><p>%s, %lu bytes: not a page.</p>"), title, title, (unsigned long)b->src.size());
   char up[400];
   size_t upLen = 0;
   up[0] = 0;
   if (UrlEncode(up, sizeof(up), upLen, path, name - path, PSTR("/"))) say(PSTR("<p><a href=\"file://%s\">Its folder</a></p>"), up);
   b->src.close();
   ended = true;
   return Result{ Done, 0 };
}

// A message to the C64 after what `out` holds, as HTML for the browser.
FLASHMEM void ModemClient::say(const char *format, ...)
{
   va_list args;
   va_start(args, format);
   const int n = vsnprintf((char *)b->out + inLen, OutSize - inLen, format, args);
   va_end(args);
   if (n > 0) inLen += min(n, (int)(OutSize - inLen - 1));
}

// A +tr fetch that is no page: its body to TempPath, then to b->path, as a
// .www download is saved, and the C64 told where. The body's start is in[inPos,
// inLen). Done even if the card fails, so the C64 gets the message saying so.
FLASHMEM Result ModemClient::startSave()
{
   SD.remove(TempPath);
   Output = SD.open(TempPath, FILE_WRITE);
   saving = strip = true;   // strip, so data() is `out`, where the messages go
   saved = 0;
   const uint16_t from = inPos, first = inLen - inPos;
   inPos = inLen = 0;

   // A page names the file, so it never replaces one: name1.zip, name2.zip...
   char *const name = b->path + strlen(Dir);
   bool named = !SD.exists(b->path);
   if (!named)
   {
      char base[MaxNameLen + 1];
      strcpy(base, name);
      for (unsigned n = 1; n < 1000 && !named && NumberedName(name, sizeof(base), base, n); n++) named = !SD.exists(b->path);
      if (!named) strcpy(name, base);
   }

   char title[96], where[160];
   HtmlText(title, sizeof(title), name);
   HtmlText(where, sizeof(where), b->path);
   say(PSTR("<title>%s</title><p>Saving to %s"), title, where);
   if (remaining >= 0) say(PSTR(", expecting %lu bytes"), (unsigned long)(remaining + first));
   say(PSTR(".</p>"));

   if (!named) { endSave(PSTR("no name for it was free")); return Result{ Done, 0 }; }
   if (!Output) { endSave(PSTR("the card would not open it")); return Result{ Done, 0 }; }
   if (first && Output.write(b->in + from, first) != first) { endSave(PSTR("the card would not take it")); return Result{ Done, 0 }; }
   saved = first;
   if (remaining == 0) endSave(nullptr);
   return Result{ Done, 0 };
}

// What has arrived, to the file: a few buffers a poll, so +++ and the TR
// button are still seen. Complete as fill() takes a page to be.
FLASHMEM void ModemClient::saveSome()
{
   inPos = inLen = 0;
   for (uint8_t reads = 0; reads < 16; reads++)
   {
      int got = tls ? mbedtls_ssl_read(&b->ssl, b->in, InSize) : RecvNow(sock, b->in, InSize);
      if (got == MBEDTLS_ERR_SSL_WANT_READ || got == MBEDTLS_ERR_SSL_WANT_WRITE)
      {
         if (millis() - lastData > IoTimeoutMs) endSave(PSTR("the server stopped sending"));
         return;
      }
      if (got <= 0)
      {
         const bool whole = remaining < 0 && (tls ? got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY : got == 0);
         endSave(whole ? nullptr : PSTR("it was cut short"));
         return;
      }
      lastData = millis();
      if (remaining >= 0)
      {
         if (got > remaining) got = remaining;
         remaining -= got;
      }
      if (Output.write(b->in, got) != (size_t)got) { endSave(PSTR("the card would not take it")); return; }
      saved += got;
      if (remaining == 0) { endSave(nullptr); return; }
   }
}

// The file kept under its name (why null), or removed, and the C64 told which.
FLASHMEM void ModemClient::endSave(const char *why)
{
   Output.close();
   saving = false;
   ended = true;
   if (!why)
   {
      if (SD.rename(TempPath, b->path)) { say(PSTR("<p>Saved, %lu bytes.</p>"), (unsigned long)saved); return; }
      why = PSTR("it could not be renamed");
   }
   SD.remove(TempPath);
   say(PSTR("<p>Not saved: %s, after %lu bytes.</p>"), why, (unsigned long)saved);
}

FLASHMEM Result ModemClient::dial(Url &url, bool fetch, bool cut, bool announce)
{
   char *line = fetch ? (char *)mbedtls_calloc(1, LineSize) : nullptr;
   if (fetch && !line) return Result{ Request, 0 };
   struct Freed { char *p; ~Freed() { mbedtls_free(p); } } freed{ line };
   char disposition[MaxNameLen + 1];

   for (uint8_t hops = 0; ; hops++)
   {
      if (url.tls)   // here, not once: an http:// fetch can redirect to https://
      {
         Result setup = ModemTlsSetup();
         if (setup.stage != Done) { stop(); return setup; }
      }
      IPAddress remote;
      DNSClient dns;
      dns.begin(Ethernet.dnsServerIP());
      uint32_t start = millis();
      if (dns.getHostByName(url.host, remote) != 1) FAIL(Dns, millis() - start);
      start = millis();
      if (!open(remote, url.port)) FAIL(Connect, millis() - start);
      tls = url.tls;
      int ret;
      if (tls)
      {
         ret = mbedtls_ssl_setup(&b->ssl, &Tls->conf);
         if (ret == 0) ret = mbedtls_ssl_set_hostname(&b->ssl, url.host);
         if (ret != 0) FAIL(TlsSetup, -ret);
         mbedtls_ssl_set_bio(&b->ssl, sock, NetSend, NetRecv, nullptr);
         while ((ret = mbedtls_ssl_handshake(&b->ssl)) != 0)
         {
            if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) FAIL(Verify, mbedtls_ssl_get_verify_result(&b->ssl));
            if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) FAIL(Handshake, -ret);
         }
      }
      if (!fetch)
      {
         if (tls) mbedtls_ssl_set_bio(&b->ssl, sock, NetSend, RecvNow, nullptr);
         return Result{ Done, 0 };
      }

      char port[8] = "";
      if (url.port != (url.tls ? 443 : 80)) snprintf(port, sizeof(port), ":%u", url.port);
      int reqLen = snprintf(line, LineSize,
         "GET %s HTTP/1.0\r\nHost: %s%s\r\nUser-Agent: TeensyROM\r\nConnection: close\r\n\r\n", url.path, url.host, port);
      if (reqLen <= 0 || reqLen >= (int)LineSize) FAIL(Request, 0);
      for (int off = 0; off < reqLen; )
      {
         ret = tls ? mbedtls_ssl_write(&b->ssl, (const unsigned char *)line + off, reqLen - off)
                   : NetSend(sock, (const unsigned char *)line + off, reqLen - off);
         if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
         if (ret <= 0) FAIL(Request, -ret);
         off += ret;
      }

      // The headers as Exchange takes them, so what follows the blank line is
      // the start of the body, already in `in`.
      HeadReader head(line, disposition);
      while (!head.done)
      {
         ret = tls ? mbedtls_ssl_read(&b->ssl, b->in, InSize) : NetRecv(sock, b->in, InSize);
         if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
         if (ret == MBEDTLS_ERR_SSL_TIMEOUT) FAIL(ReadTimeout, 0);
         if (ret <= 0) FAIL(Response, ret < 0 ? -ret : 0);
         size_t at = 0;
         if (!head.take(b->in, ret, at, url)) FAIL(Response, head.error);
         inPos = at;
         inLen = ret;
      }
      if (IsRedirect(head.status))
      {
         if (!head.location) FAIL(Redirect, head.status);
         if (hops == MaxRedirects) FAIL(Redirect, 0);
         continue;   // open() stops this connection
      }
      if (head.status != 200) FAIL(HttpStatus, head.status);
      remaining = head.length;
      const bool text = head.text;
      // Named as a .www download is, from the response and the URL it came from
      // after any redirects.
      if (cut && !text) OutputPath(url, disposition, b->path);

      kind = Kind::Fetch;
      lastData = millis();
      if (tls) mbedtls_ssl_set_bio(&b->ssl, sock, NetSend, RecvNow, nullptr);
      if (remaining >= 0)
      {
         if (inLen - inPos > remaining) inLen = inPos + remaining;
         remaining -= inLen - inPos;
         if (remaining == 0) ended = true;
      }
      if (cut && !text) return startSave();
      if (cut)
      {
         strip = true;
         b->html.reset();
         uint16_t at = 0;
         if (announce || hops)
         {
            char where[BaseMax + 1];
            char port[8] = "";
            if (url.port != (url.tls ? 443 : 80)) snprintf(port, sizeof(port), ":%u", url.port);
            const int n = snprintf(where, sizeof(where), PSTR("%s://%s%s%s"), url.tls ? PSTR("https") : PSTR("http"), url.host, port, url.path);
            if (n > 0 && n < (int)sizeof(where)) at = baseTag(where);
         }
         filter(inPos, at);
      }
      return Result{ Done, 0 };
   }
}
#undef FAIL

// ---- The dial strings ----------------------------------------------------------

// The line as typed, case and all: the SwiftLink lower-cases what it keeps in
// TxMsg, and a URL's path is case-sensitive. KeepTypedKey keeps this copy at the
// same offsets, so a pointer into TxMsg finds its own text here.
static char TypedLine[TxMsgMaxSize];

FLASHMEM static const char *StageText(uint8_t stage)
{
   switch (stage)
   {
      case CaFile:      return PSTR("no ca.pem");
      case CaParse:     return PSTR("bad ca.pem");
      case Trng:
      case DrbgSeed:    return PSTR("no random source");
      case Dns:         return PSTR("name not found");
      case Connect:     return PSTR("no connection");
      case TlsSetup:    return PSTR("tls setup failed");
      case Handshake:   return PSTR("secure connection failed");
      case Verify:      return PSTR("certificate not trusted");
      case Request:     return PSTR("request not sent");
      case Response:    return PSTR("response not understood");
      case HttpStatus:  return PSTR("server refused");
      case ReadTimeout: return PSTR("server stopped sending");
      case Redirect:    return PSTR("redirect refused");
      case LocalFile:   return PSTR("not on the card");
   }
   return PSTR("failed");
}

// A line to the C64 before the dial's wait, sent before it starts.
FLASHMEM static void Announce(const char *msg)
{
   AddVerboseToPETSCIIStrToRxQueueLN(msg);
   FlushRxQueue();
}

// A dial's outcome, as the SwiftLink answers it.
FLASHMEM static ATRespCode DialAnswer(const Result &r)
{
   if (r.stage == Done) return ATRC_CONNECT;
   char msg[64];
   snprintf(msg, sizeof(msg), PSTR("*%s ($%02X/%lu)*"), StageText(r.stage), r.stage, (unsigned long)r.value);
   AddVerboseToPETSCIIStrToRxQueueLN(msg);
   return ATRC_NO_ANSWER;
}

// file:///<path>, `len` bytes of the typed line from its third "/": the file,
// or for /rewrite the URL its query makes.
FLASHMEM static ATRespCode DialFile(const char *typed, size_t len, bool cut)
{
   char *const text = (char *)mbedtls_calloc(1, LineSize);
   if (!text) return ATRC_ERROR;
   struct Freed { void *p; ~Freed() { mbedtls_free(p); } } freedText{ text };
   snprintf(text, LineSize, "%.*s", (int)len, typed);
   len = strlen(text);
   if (len && text[len - 1] == '"') text[--len] = 0;
   if (text[0] != '/') return DialAnswer(Result{ LocalFile, 1 });   // a host, which no card has
   char *const query = strchr(text, '?');
   text[strcspn(text, "?#")] = 0;

   if (query && strcasecmp(text, PSTR("/rewrite")) == 0)
   {
      char *const target = (char *)mbedtls_calloc(1, LineSize);
      if (!target) return ATRC_ERROR;
      struct Freed freedTarget{ target };
      if (!Rewrite(target, sizeof(Url::path), query + 1)) return DialAnswer(Result{ LocalFile, 2 });
      if (strncasecmp(target, PSTR("file:///"), 8) == 0)
      {
         strcpy(text, target + 7);
         text[strcspn(text, "?#")] = 0;
         if (!PercentDecode(text, false)) return DialAnswer(Result{ LocalFile, 1 });
         target[strcspn(target, "?#")] = 0;
         Announce(PSTR("Reading the card..."));
         return DialAnswer(client.dialFile(text, cut, target));
      }
      Url *url = (Url *)mbedtls_calloc(1, sizeof(Url));
      if (!url) return ATRC_ERROR;
      struct Freed freedUrl{ url };
      for (char *c = target; *c != ':'; c++) *c = tolower(*c);
      if (!ParseUrl(target, *url)) return DialAnswer(Result{ LocalFile, 2 });
      char msg[64];
      snprintf(msg, sizeof(msg), PSTR("Trying %s..."), url->host);
      Announce(msg);
      return DialAnswer(client.dial(*url, true, cut, true));
   }

   if (!PercentDecode(text, false)) return DialAnswer(Result{ LocalFile, 1 });
   Announce(PSTR("Reading the card..."));
   return DialAnswer(client.dialFile(text, cut, nullptr));
}

FLASHMEM ATRespCode AT_HostDial(char *CmdArg)
{
   const char *typed = TypedLine + (CmdArg - TxMsg);
   const bool cutFile = strncasecmp(typed, PSTR("file+tr://"), 10) == 0;
   const bool file = cutFile || strncasecmp(typed, PSTR("file://"), 7) == 0;
   const bool cut = cutFile || strncasecmp(typed, PSTR("https+tr://"), 11) == 0 || strncasecmp(typed, PSTR("http+tr://"), 10) == 0;
   const bool fetch = cut || file || strncasecmp(typed, "https://", 8) == 0 || strncasecmp(typed, "http://", 7) == 0;
   const bool stream = strncasecmp(typed, PSTR("tls://"), 6) == 0;
   if (!fetch && !stream) return AT_DT(CmdArg);

   SwiftRegStatus |= SwiftStatusDCD;
   ATRespCode resp = AT_C(NULL);
   if (resp != ATRC_OK) return resp;
   if (file) return DialFile(typed + (cutFile ? 10 : 7), strlen(CmdArg) - (cutFile ? 10 : 7), cutFile);

   // tls://host:port takes the https:// parse, and nothing after the port.
   char text[TxMsgMaxSize + 2];
   if (stream) snprintf(text, sizeof(text), PSTR("https://%.*s"), (int)strlen(CmdArg) - 6, typed + 6);
   else snprintf(text, sizeof(text), "%.*s", (int)strlen(CmdArg), typed);
   for (char *c = text; *c != ':'; c++) *c = tolower(*c);   // ParseUrl takes the scheme in lower case
   if (cut)   // and knows only https:// and http://
   {
      char *colon = strchr(text, ':');
      memmove(colon - 3, colon, strlen(colon) + 1);
   }
   size_t len = strlen(text);
   if (len && text[len - 1] == '"') text[--len] = 0;
   Url *url = (Url *)mbedtls_calloc(1, sizeof(Url));
   if (!url) return ATRC_ERROR;
   struct Freed { Url *p; ~Freed() { mbedtls_free(p); } } freed{ url };
   if (!ParseUrl(text, *url) || (stream && strcmp(url->path, "/") != 0))
   {
      AddVerboseToPETSCIIStrToRxQueueLN(PSTR("not a URL"));
      return ATRC_ERROR;
   }

   char msg[64];
   snprintf(msg, sizeof(msg), PSTR("Trying %s..."), url->host);
   Announce(msg);
   return DialAnswer(client.dial(*url, fetch, cut));
}

FLASHMEM ATRespCode AT_HostBrowse(char *)
{
   AddVerboseToPETSCIIStrToRxQueueLN(PSTR("no browser in this host"));
   return ATRC_ERROR;
}

// Called by the SwiftLink's poll with each key it takes into TxMsg, before it
// lower-cases it.
FLASHMEM static void KeepTypedKey(uint8_t key)
{
   if (TypedKeyStored(TxMsgOffset, key)) TypedLine[TxMsgOffset] = CaseKept(key);
}

// ---- Starting the C64 ------------------------------------------------------------

// A cartridge that turns itself off: EasyFlash bank 0's ROMH, in Ultimax mode,
// which a C128 boots in C64 mode. It copies the last five instructions to $0200
// and runs them there, as the KERNAL replaces the ROM they ran from:
//
//   E000  78        sei               0200  A9 80     lda #$80
//   E001  D8        cld               0202  8D 02 DE  sta $de02   ; EasyFlash control: LED on, cartridge off
//   E002  A2 FF     ldx #$ff          0205  A9 A5     lda #$a5
//   E004  9A        txs               0207  8D 00 DF  sta $df00   ; StubDone, in EZFlashRAM
//   E005  A2 0C     ldx #12           020A  6C FC FF  jmp ($fffc) ; the KERNAL's reset
//   E007  BD 13 E0  lda $e013,x
//   E00A  9D 00 02  sta $0200,x
//   E00D  CA        dex
//   E00E  10 F7     bpl $e007
//   E010  4C 00 02  jmp $0200
//   E013            (the 13 bytes at $0200)
//   E020  40        rti               ; NMI and IRQ, until the KERNAL's vectors
//
// $DF00 is written with the cartridge already off: IO2 still reaches this
// host's EasyFlash handler, and the flag tells the host the C64 no longer
// reads the ROM, so the SwiftLink can take IO1.
static const uint8_t BootStub[] PROGMEM = {
   0x78, 0xD8, 0xA2, 0xFF, 0x9A, 0xA2, 0x0C, 0xBD, 0x13, 0xE0, 0x9D, 0x00, 0x02, 0xCA, 0x10, 0xF7,
   0x4C, 0x00, 0x02,
   0xA9, 0x80, 0x8D, 0x02, 0xDE, 0xA9, 0xA5, 0x8D, 0x00, 0xDF, 0x6C, 0xFC, 0xFF,
   0x40,
};
static constexpr uint8_t StubDone = 0xA5;
static constexpr uint16_t StubRti = 0x20;
static_assert(sizeof(BootStub) == StubRti + 1, "the RTI ends the stub");

// The program from the .tls file, read and checked before the C64 is touched,
// so a bad file returns to the menu with the machine as it was.
static uint8_t *Prg;
static uint32_t PrgLen;
static uint16_t PrgLoad;

// BASIC's own pointers ($2B TXTTAB, $2D VARTAB) and line link after NEW, which
// is the cold start's last step before READY: the program goes in after it.
static constexpr uint16_t BasicStart = 0x0801;

FLASHMEM static bool PeekC64(uint16_t addr, uint8_t *buf, uint32_t len)
{
   return PerformDMA(DMA_READ, addr, buf, len, DMA_ADDR_INCREMENT) && CloseDMA();
}

FLASHMEM static bool PokeC64(uint16_t addr, uint8_t *buf, uint32_t len)
{
   return PerformDMA(DMA_WRITE, addr, buf, len, DMA_ADDR_INCREMENT) && CloseDMA();
}

FLASHMEM static void ModemWait(uint32_t ms)
{
   const uint32_t start = millis();
   while (millis() - start < ms)
   {
      FollowVideoStd();
      if (BtnPressed) Exit(Done, 0);
   }
}

FLASHMEM static bool BasicReady()
{
   uint8_t vector[2], pointers[4], link[2];
   return PeekC64(0x0302, vector, 2) && PeekC64(0x002B, pointers, 4) && PeekC64(BasicStart, link, 2) &&
          vector[0] == 0x83 && vector[1] == 0xA4 &&                       // IMAIN: BASIC's main loop
          pointers[0] == 0x01 && pointers[1] == 0x08 && pointers[2] == 0x03 && pointers[3] == 0x08 &&
          link[0] == 0 && link[1] == 0;
}

// The launched file, the heaps and the SwiftLink's buffers, then the boot
// cartridge. The C64 is not touched before the file has passed.
FLASHMEM static void ModemSetup(const VmLaunchRecord &launch)
{
   NetSetup();
   mbedtls_memory_buffer_alloc_init((unsigned char *)(Ram2Base + NetHeapSize), HeapSize);
   if (!client.begin()) ReturnToMenu(TlsSetup, 0);

   File f = SD.open(launch.content, FILE_READ);
   if (!f) ReturnToMenu(Program, 0);
   const uint32_t size = f.size();
   if (!PrgSizeFits(size)) { f.close(); ReturnToMenu(Program, 0); }
   if (size)
   {
      Prg = (uint8_t *)mbedtls_calloc(1, size);
      if (!Prg || f.read(Prg, size) != size) { f.close(); ReturnToMenu(Program, 0); }
      PrgLoad = Prg[0] | (Prg[1] << 8);
      PrgLen = size - 2;
      if (!PrgPlaceFits(PrgLoad, PrgLen)) { f.close(); ReturnToMenu(Program, PrgLoad); }
   }
   f.close();

   InitHndlr_SwiftLink();
   for (unsigned i = 0; i < 2; i++) memset(RAM_Image + i * 8192, 0xFF, 8192);
   memcpy_P(RAM_Image + 8192, BootStub, sizeof(BootStub));
   for (unsigned v = 0x1FFA; v < 0x2000; v += 2) { RAM_Image[8192 + v] = StubRti; RAM_Image[8192 + v + 1] = 0xE0; }
   RAM_Image[8192 + 0x1FFC] = 0x00;   // reset: $E000
   PresentEasyFlash();
   ModemMode = true;
   doReset = true;
}

// Runs once the reset is released: the stub, BASIC, the program, then the
// modem until the TR button.
FLASHMEM static void ModemSession()
{
   uint32_t start = millis();
   while (EZFlashRAM[0] != StubDone)
   {
      if (millis() - start > 3000) Exit(Boot, 0);
      FollowVideoStd();
      if (BtnPressed) Exit(Done, 0);
   }
   IOHandler[IOH_None] = &IOHndlr_SwiftLink;   // the slot this host never selects otherwise
   CurrentIOHandler = IOH_None;
   SetGameDeassert;
   SetExROMDeassert;

   // A KERNAL boot takes about two seconds; DMA while its RAM test runs is no
   // use, and right after a C128's reset it can hang the boot.
   ModemWait(500);
   start = millis();
   while (!BasicReady())
   {
      if (millis() - start > 10000) Exit(Boot, 1);
      ModemWait(100);
   }
   ModemWait(100);   // past READY's print, into the input loop

   if (Prg)
   {
      bool ok = PokeC64(PrgLoad, Prg + 2, PrgLen);
      if (ok && PrgLoad == BasicStart)
      {
         // VARTAB, ARYTAB and STREND at its end, as LOAD leaves them, and RUN in
         // the keyboard buffer. On the stack, not in flash: the DMA reads them
         // from the PHI2 interrupt.
         const uint16_t end = BasicStart + PrgLen;
         uint8_t pointers[6] = { (uint8_t)end, (uint8_t)(end >> 8), (uint8_t)end, (uint8_t)(end >> 8), (uint8_t)end, (uint8_t)(end >> 8) };
         uint8_t run[4] = { 'R', 'U', 'N', 13 };
         uint8_t count = sizeof(run);
         ok = PokeC64(0x002D, pointers, sizeof(pointers)) && PokeC64(0x0277, run, sizeof(run)) && PokeC64(0x00C6, &count, 1);
      }
      mbedtls_free(Prg);
      Prg = nullptr;
      if (!ok) Exit(Boot, 2);
   }

   while (true)
   {
      FollowVideoStd();
      if (BtnPressed) Exit(Done, 0);
      PollingHndlr_SwiftLink();
   }
}
