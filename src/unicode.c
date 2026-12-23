#include "case.h"
#include "internal.h"
#include <string.h>

// White space and line breaks as JavaScript defines them.
bool blank(int unit) {
  if (unit < 128)
    return unit == ' ' || (unit >= '\t' && unit <= '\r');
  return unit == 0xa0 || unit == 0x1680 || (unit >= 0x2000 && unit <= 0x200a) ||
         unit == 0x2028 || unit == 0x2029 || unit == 0x202f || unit == 0x205f ||
         unit == 0x3000 || unit == 0xfeff;
}
// The terminating NUL stops this inside the string, even within a character.
int space(const char *s) {
  const unsigned char *p = (const unsigned char *)s;
  if (*p < 128)
    return blank(*p);
  Units u = {p, p + 3, 0};
  return blank(next_unit(&u)) ? (int)(u.p - p) : 0;
}
const char *skip_space(const char *s) {
  for (int n; (n = space(s));)
    s += n;
  return s;
}
const char *trim_space(const char *start, const char *end) {
  for (const char *p; end > start; end = p) {
    p = end - 1;
    while (p > start && (*p & 0xc0) == 0x80)
      p--;
    if (space(p) != end - p)
      break;
  }
  return end;
}

static int utf8(char *out, int x) {
  if (x < 128) {
    *out = (char)x;
    return 1;
  }
  int n = x < 0x800 ? 2 : x < 0x10000 ? 3 : 4;
  for (int i = n; --i; x >>= 6)
    out[i] = (char)(0x80 | (x & 63));
  *out = (char)(0xf00 >> n | x);
  return n;
}
static bool half(const char *s, int kind) {
  return (unsigned char)s[0] == 0xed && (s[1] & 0xf0) == kind;
}
// Text may hold half of a surrogate pair. Where two halves meet they become
// the one character they stand for, so the result can end up shorter.
size_t append_text(char *out, size_t len, const char *s, size_t n) {
  if (len > 2 && n > 2 && half(s, 0xb0) && half(out + len - 3, 0xa0)) {
    char *high = out + len - 3;
    int x = 0x10000 + ((high[1] & 15) << 16 | (high[2] & 63) << 10 |
                       (s[1] & 15) << 6 | (s[2] & 63));
    len += (size_t)utf8(high, x) - 3;
    s += 3;
    n -= 3;
  }
  if (n)
    memcpy(out + len, s, n);
  return len + n;
}
size_t append_char(char *out, size_t len, int x) {
  char text[4];
  return append_text(out, len, text, (size_t)utf8(text, x));
}

static int recase(const CaseRange *r, size_t count, int x) {
  size_t low = 0;
  while (low < count) {
    size_t mid = (low + count) / 2;
    if (r[mid].last < x)
      low = mid + 1;
    else
      count = mid;
  }
  r += low;
  return r->first <= x && r->last >= x && (x - r->first) % r->step == 0
             ? x + r->delta
             : x;
}
#define COUNT(table) (sizeof table / sizeof *table)
static int upper(int x) {
  return x < 128 ? x - 32 * (x >= 'a' && x <= 'z')
                 : recase(to_upper, COUNT(to_upper) - 1, x);
}
static int lower(int x) {
  return x < 128 ? x + 32 * (x >= 'A' && x <= 'Z')
                 : recase(to_lower, COUNT(to_lower) - 1, x);
}
int fold(int unit) {
  int x = upper(unit);
  return x > 0xffff || (x < 128 && unit >= 128) ? unit : x;
}
void fold_range(int low, int high, void (*add)(void *, int, int), void *to) {
  for (size_t i = 0; i < COUNT(to_upper) && to_upper[i].first <= high; i++) {
    const CaseRange *r = to_upper + i;
    int first = r->first, last = r->last < high ? r->last : high;
    if (first < low)
      first += (low - first + r->step - 1) / r->step * r->step;
    if (first > last || fold(first) == first)
      continue;
    if (r->step == 1)
      add(to, first + r->delta, last + r->delta);
    else
      for (; first <= last; first += r->step)
        add(to, first + r->delta, first + r->delta);
  }
}
static int next_char(Units *u) {
  int x = next_unit(u);
  return u->low ? 0x10000 + (x - 0xd800) * 1024 + next_unit(u) - 0xdc00 : x;
}
static const unsigned short *expansion(int x) {
  for (size_t i = 0; i < COUNT(expanded); i++)
    if (expanded[i][0] == x)
      return expanded[i] + 1;
  return NULL;
}
static bool cased(int x) {
  return x > 0 && (upper(x) != x || lower(x) != x || expansion(x));
}
// Marks and punctuation that a word can contain, near enough.
static bool inside_word(int x) {
  return x == '\'' || x == '.' || x == ':' || x == '^' || x == '`' ||
         x == 0xad || x == 0xb7 || x == 0x2019 || (x >= 0x300 && x < 0x370) ||
         (x >= 0x1dc0 && x < 0x1e00) || (x >= 0x200b && x < 0x2010);
}
V change_case(Ctx *c, V s, bool up) {
  bool ascii = true;
  for (size_t i = 0; ascii && i < s.o->len; i++)
    ascii = (unsigned char)s.o->str[i] < 128;
  // A character grows from two bytes to at most six.
  V result = string(c, NULL, ascii ? s.o->len : s.o->len * 3);
  if (result.tag != STR)
    return JS_EXCEPTION;
  char *out = result.o->str;
  size_t len = 0;
  bool word = false; // is the text so far, or its last word, cased?
  Units u = units(s);
  for (int x; (x = next_char(&u)) >= 0;) {
    const unsigned short *more = up && x >= 128 ? expansion(x) : NULL;
    if (more)
      for (int i = 0; i < 3 && more[i]; i++)
        len += (size_t)utf8(out + len, more[i]);
    else if (!up && x == 0x130) { // capital dotted I
      out[len++] = 'i';
      len += (size_t)utf8(out + len, 0x307);
    } else if (!up && x == 0x3a3 && word) { // a sigma may end a word
      Units rest = u;
      int next;
      do
        next = next_char(&rest);
      while (inside_word(next));
      len += (size_t)utf8(out + len, cased(next) ? 0x3c3 : 0x3c2);
    } else
      len += (size_t)utf8(out + len, up ? upper(x) : lower(x));
    if (!up && !ascii && !inside_word(x))
      word = cased(x);
  }
  out[len] = 0;
  result.o->len = len;
  return result;
}
