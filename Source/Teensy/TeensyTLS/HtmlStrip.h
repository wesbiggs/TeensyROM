// SPDX-License-Identifier: MIT
//
// The modem's https+tr:// and http+tr:// filter: a page's HTML cut down, as it
// streams, to what a text browser on the C64 (Source/C64/TeensyTLS/browse.a) can
// use, so the 230400-baud link carries text rather than a head of styles.
//
//   kept       the structure tags browse.a acts on (tagnames there), with
//              every attribute dropped except an <a>'s href, a <form>'s
//              action and an <input>'s type, name, value and placeholder
//   <img>      its alt text
//   <td> <th>  a space, so cells do not run together
//   dropped    with what they hold: script, style, comments, svg, template,
//              iframe, object, canvas, video, audio, select, textarea, math
//   dropped    every other tag, its text kept; <!...> and <?...?>
//   spaces     each run of white space as one space
//
// Entities pass through as they are. A file that is not HTML passes through
// with its white space collapsed. In its own header, with nothing from the
// board, so Source/Teensy/tests/teensytls-modem.test.js can run it.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

class HtmlStrip
{
public:
   static constexpr size_t ValueMax = 200;   // an attribute kept: past browse.a's 127, which it then skips
   static constexpr size_t KeptMax = 256;    // a tag's kept attributes, as they go out
   static constexpr size_t AltMax = 100;
   static constexpr size_t NameMax = 11;
   // run() writes at most 2 * n + Slack bytes for n in: a tag wholly in one
   // call comes out no longer than twice itself, and the one begun in an
   // earlier call at most Slack.
   static constexpr size_t Slack = 3 + NameMax + KeptMax + AltMax;

   void reset();
   size_t run(const uint8_t *in, size_t n, uint8_t *out);

private:
   enum State : uint8_t { Text, TagOpen, Name, Attrs, AttrName, AfterAttrName, BeforeValue, ValueQ, ValueU,
                          Bang, Comment, SkipTag };
   enum Capture : uint8_t { None, Kept, Alt };

   State state = Text;
   bool space = true;           // the last byte out was a space, or there was none yet
   uint8_t raw = 0;             // a script or style being skipped: its tag id
   uint8_t skipId = 0, skipDepth = 0;
   char name[NameMax + 1];
   uint8_t nameLen = 0, tagId = 0;
   bool close = false, selfClose = false;
   char attr[12];
   uint8_t attrLen = 0;
   char quote = 0;
   Capture capture = None;
   uint8_t dashes = 0;
   char val[ValueMax];
   uint8_t valLen = 0;
   bool valOver = false;
   char kept[KeptMax];
   uint16_t keptLen = 0;
   char alt[AltMax];
   uint8_t altLen = 0;

   uint8_t *o;

   void text(uint8_t c);
   void startTag();
   void endTag();
   void value(uint8_t c);
   void endValue();
   bool keeps() const;
   uint8_t lookup() const;
   static bool same(const char *a, const char *b, uint8_t n);
};

// Tags by id: each name and what is done with it.
namespace HtmlStripTags
{
   enum Kind : uint8_t { Keep, Img, Space, Raw, Skip };
   struct Tag { char name[HtmlStrip::NameMax]; Kind kind; };
   static constexpr uint8_t A = 1, Form = 29, Input = 45;
   static const Tag List[] PROGMEM = {
      { "", Keep },   // id 0: none
      { "a", Keep }, { "title", Keep }, { "head", Keep }, { "body", Keep },
      { "p", Keep }, { "h1", Keep }, { "h2", Keep }, { "h3", Keep }, { "h4", Keep }, { "h5", Keep }, { "h6", Keep },
      { "ul", Keep }, { "ol", Keep }, { "table", Keep }, { "blockquote", Keep }, { "pre", Keep },
      { "br", Keep }, { "div", Keep }, { "li", Keep }, { "tr", Keep }, { "hr", Keep }, { "dt", Keep }, { "dd", Keep },
      { "section", Keep }, { "article", Keep }, { "header", Keep }, { "footer", Keep }, { "nav", Keep }, { "form", Keep },
      { "img", Img }, { "td", Space }, { "th", Space },
      { "script", Raw }, { "style", Raw },
      { "svg", Skip }, { "template", Skip }, { "iframe", Skip }, { "object", Skip }, { "canvas", Skip },
      { "video", Skip }, { "audio", Skip }, { "select", Skip }, { "textarea", Skip }, { "math", Skip },
      { "input", Keep },
   };
   static constexpr uint8_t Count = sizeof(List) / sizeof(List[0]);
   static_assert(Count == Input + 1, "Input is the last tag");

   // The attributes kept, by tag, NUL-separated and ended by an empty name.
   static const char AKeeps[] PROGMEM = "href\0";
   static const char FormKeeps[] PROGMEM = "action\0";
   static const char InputKeeps[] PROGMEM = "type\0name\0value\0placeholder\0";
}

// memcmp's job, here because libc's code stays in ITCM.
FLASHMEM bool HtmlStrip::same(const char *a, const char *b, uint8_t n)
{
   while (n--) if (*a++ != *b++) return false;
   return true;
}

FLASHMEM void HtmlStrip::reset()
{
   *this = HtmlStrip();
}

FLASHMEM uint8_t HtmlStrip::lookup() const
{
   if (nameLen == 0 || nameLen > NameMax - 1) return 0;
   for (uint8_t id = 1; id < HtmlStripTags::Count; id++)
      if (same(HtmlStripTags::List[id].name, name, nameLen + 1)) return id;
   return 0;
}

// A byte of text, white space collapsed; nothing while skipping.
FLASHMEM void HtmlStrip::text(uint8_t c)
{
   if (raw || skipDepth) return;
   if (c <= ' ')
   {
      if (space) return;
      c = ' ';
   }
   space = c == ' ';
   *o++ = c;
}

FLASHMEM void HtmlStrip::startTag()
{
   state = TagOpen;
   nameLen = attrLen = altLen = tagId = 0;
   keptLen = 0;
   close = selfClose = false;
   capture = None;
}

FLASHMEM void HtmlStrip::value(uint8_t c)
{
   if (capture == Kept)
   {
      if (valLen < ValueMax) val[valLen++] = c;
      else valOver = true;
   }
   else if (capture == Alt && altLen < AltMax)
   {
      if (c <= ' ' || c == '<' || c == '>') c = ' ';
      if (c != ' ' || (altLen && alt[altLen - 1] != ' ')) alt[altLen++] = c;
   }
}

// Whether the attribute in attr is one the tag being read keeps.
FLASHMEM bool HtmlStrip::keeps() const
{
   using namespace HtmlStripTags;
   const char *list = tagId == A ? AKeeps : tagId == Form ? FormKeeps : tagId == Input ? InputKeeps : nullptr;
   if (!list || attrLen >= sizeof(attr)) return false;
   for (; *list; list += strlen(list) + 1)
      if (strlen(list) == attrLen && same(list, attr, attrLen)) return true;
   return false;
}

// A kept attribute's value ended: the attribute onto kept, quoted with the
// quote it holds none of; left out whole if it ran long, holds both quotes or
// would not fit.
FLASHMEM void HtmlStrip::endValue()
{
   if (capture != Kept) { capture = None; return; }
   capture = None;
   if (valOver) return;
   bool dq = false, sq = false;
   for (uint8_t i = 0; i < valLen; i++)
   {
      dq |= val[i] == '"';
      sq |= val[i] == '\'';
   }
   if (dq && sq) return;
   if (keptLen + 4u + attrLen + valLen > KeptMax) return;
   // A repeated attribute is kept once, as a browser reads the first.
   for (uint16_t i = 0; i + attrLen + 1u < keptLen; i++)
      if (kept[i] == ' ' && same(kept + i + 1, attr, attrLen) && kept[i + 1 + attrLen] == '=') return;
   const char q = dq ? '\'' : '"';
   kept[keptLen++] = ' ';
   memcpy(kept + keptLen, attr, attrLen);
   keptLen += attrLen;
   kept[keptLen++] = '=';
   kept[keptLen++] = q;
   memcpy(kept + keptLen, val, valLen);
   keptLen += valLen;
   kept[keptLen++] = q;
}

FLASHMEM void HtmlStrip::endTag()
{
   using namespace HtmlStripTags;
   state = Text;
   endValue();
   name[nameLen > NameMax ? NameMax : nameLen] = 0;
   const uint8_t id = lookup();
   if (raw)   // reached only by its own end tag
   {
      raw = 0;
      return;
   }
   if (skipDepth)
   {
      if (id == skipId)
      {
         if (close) skipDepth--;
         else if (!selfClose) skipDepth++;
      }
      return;
   }
   const Kind kind = List[id].kind;
   if (id == 0) return;
   if (kind == Raw)
   {
      if (!close && !selfClose) raw = id;
      return;
   }
   if (kind == Skip)
   {
      if (!close && !selfClose)
      {
         skipId = id;
         skipDepth = 1;
      }
      return;
   }
   if (kind == Img)
   {
      for (uint8_t i = 0; i < altLen; i++) text(alt[i]);
      return;
   }
   if (kind == Space)
   {
      text(' ');
      return;
   }
   *o++ = '<';
   if (close) *o++ = '/';
   for (const char *c = List[id].name; *c; c++) *o++ = *c;
   if (!close) for (uint16_t i = 0; i < keptLen; i++) *o++ = kept[i];
   *o++ = '>';
}

FLASHMEM size_t HtmlStrip::run(const uint8_t *in, size_t n, uint8_t *out)
{
   o = out;
   for (size_t i = 0; i < n; i++)
   {
      uint8_t c = in[i];
      const bool ws = c <= ' ';
      const bool letter = (c | 0x20) >= 'a' && (c | 0x20) <= 'z';
      switch (state)
      {
         case Text:
            if (c == '<') startTag();
            else text(c);
            break;

         case TagOpen:
            if (c == '/') { close = true; state = Name; }
            else if (raw) { state = Text; i--; }   // inside a script, only an end tag counts
            else if (c == '!') { dashes = 0; state = Bang; }
            else if (c == '?') state = SkipTag;
            else if (letter) { state = Name; name[nameLen++] = c | 0x20; }
            else { state = Text; text('<'); i--; }   // no tag: the "<" was text
            break;

         case Name:
            if (letter || (c >= '0' && c <= '9') || c == '-' || c == ':')
            {
               if (nameLen < NameMax) name[nameLen] = letter ? c | 0x20 : c;
               if (nameLen <= NameMax) nameLen++;
               break;
            }
            if (raw)
            {
               name[nameLen > NameMax ? NameMax : nameLen] = 0;
               if (!close || lookup() != raw) { state = Text; i--; break; }
            }
            name[nameLen > NameMax ? NameMax : nameLen] = 0;
            tagId = lookup();
            state = Attrs;
            i--;
            break;

         case Attrs:
            if (c == '>') endTag();
            else if (c == '/') selfClose = true;
            else if (!ws) { selfClose = false; attrLen = 0; state = AttrName; i--; }
            break;

         case AttrName:
            if (c == '=') state = BeforeValue;
            else if (c == '>') endTag();
            else if (ws) state = AfterAttrName;
            else if (c == '/') { selfClose = true; state = Attrs; }
            else if (attrLen < sizeof(attr)) attr[attrLen++] = letter ? c | 0x20 : c;
            break;

         case AfterAttrName:
            if (c == '=') state = BeforeValue;
            else if (c == '>') endTag();
            else if (!ws) { attrLen = 0; state = AttrName; i--; }
            break;

         case BeforeValue:
            if (ws) break;
            if (c == '>') { endTag(); break; }
            capture = None;
            if (keeps())
            {
               capture = Kept;
               valLen = 0;
               valOver = false;
            }
            else if (attrLen == 3 && same(attr, "alt", 3) && nameLen == 3 && same(name, "img", 3))
            {
               capture = Alt;
               altLen = 0;
            }
            if (c == '"' || c == '\'') { quote = c; state = ValueQ; }
            else { state = ValueU; i--; }
            break;

         case ValueQ:
            if (c == quote) { endValue(); state = Attrs; }
            else value(c);
            break;

         case ValueU:
            if (ws) { endValue(); state = Attrs; }
            else if (c == '>') endTag();
            else value(c);
            break;

         case Bang:
            if (c == '-' && ++dashes == 2) { dashes = 0; state = Comment; }
            else if (c == '>') state = Text;
            else if (c != '-') state = SkipTag;
            break;

         case Comment:
            if (c == '-') { if (dashes < 2) dashes++; }
            else if (c == '>' && dashes == 2) state = Text;
            else dashes = 0;
            break;

         case SkipTag:
            if (c == '>') state = Text;
            break;
      }
   }
   return o - out;
}
