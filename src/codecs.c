#include "internal.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

V root(V);
enum { JSON_DEPTH = 64 };
typedef struct {
  Ctx *c;
  char *p;
  size_t len, cap;
} Buf;
static void append(Buf *b, const char *s, size_t n) {
  if (!n || b->c->failed)
    return;
  if (n >= SIZE_MAX / 2 - b->len) {
    JS_ThrowOutOfMemory(b->c);
    return;
  }
  if (b->len + n >= b->cap) {
    size_t cap = (b->len + n + 1) * 2;
    char *p = mem(b->c, b->p, cap);
    if (!p)
      return;
    b->p = p;
    b->cap = cap;
  }
  b->len = append_text(b->p, b->len, s, n);
  b->p[b->len] = 0;
}
static void byte(Buf *b, char x) { append(b, &x, 1); }
static V finish(Buf *b) {
  V v = b->c->failed ? JS_EXCEPTION : string(b->c, b->p ? b->p : "", b->len);
  mem(b->c, b->p, 0);
  return v;
}
typedef struct {
  Ctx *c;
  const char *p, *end;
} Reader;
static int peek(Reader *r) {
  return r->p == r->end ? -1 : (unsigned char)*r->p;
}
static bool take(Reader *r, int ch) {
  if (peek(r) != ch)
    return false;
  r->p++;
  return true;
}
static void ws(Reader *r) {
  while (take(r, ' ') || take(r, '\n') || take(r, '\r') || take(r, '\t')) {
  }
}
static V invalid(Ctx *c) {
  return c->failed ? JS_EXCEPTION : fail(c, "SyntaxError", "invalid JSON");
}
static int hex4(Reader *r) {
  int n = 0;
  for (int i = 0; i < 4; i++) {
    int ch = peek(r);
    if (!isxdigit(ch))
      return -1;
    n = n * 16 + (isdigit(ch) ? ch - '0' : tolower(ch) - 'a' + 10);
    r->p++;
  }
  return n;
}
static V read_string(Reader *r) {
  Buf b = {.c = r->c};
  while (!r->c->failed && peek(r) >= 32) {
    if (take(r, '"'))
      return finish(&b);
    if (!take(r, '\\')) {
      const char *start = r->p;
      while (peek(r) >= 32 && peek(r) != '"' && peek(r) != '\\')
        r->p++;
      append(&b, start, (size_t)(r->p - start));
      continue;
    }
    if (take(r, 'u')) {
      int x = hex4(r);
      if (x < 0)
        break;
      char text[4];
      append(&b, text, append_char(text, 0, x));
    } else {
      const char *esc = "\"\\/bfnrt";
      const char *q = peek(r) > 0 ? strchr(esc, peek(r)) : NULL;
      if (!q)
        break;
      byte(&b, "\"\\/\b\f\n\r\t"[q - esc]);
      r->p++;
    }
  }
  mem(r->c, b.p, 0);
  return invalid(r->c);
}
static bool digits(Reader *r) {
  const char *start = r->p;
  while (isdigit(peek(r)))
    r->p++;
  return start != r->p;
}
static V read_value(Reader *r, int depth) {
  Ctx *c = r->c;
  if (depth > JSON_DEPTH || c->failed || !tick(c))
    return invalid(c);
  ws(r);
  if (take(r, '"'))
    return read_string(r);
  bool list = take(r, '[');
  if (list || take(r, '{')) {
    V out = list ? array(c) : object(c, c->object_proto);
    char close = list ? ']' : '}';
    ws(r);
    if (take(r, close))
      return out;
    size_t index = 0;
    do {
      Key key = NO_KEY;
      if (!list) {
        ws(r);
        if (!take(r, '"'))
          return invalid(c);
        key = value_key(c, read_string(r));
        ws(r);
        if (!key.bits || !take(r, ':'))
          return invalid(c);
      }
      V val = read_value(r, depth + 1);
      if (c->failed)
        return JS_EXCEPTION;
      if (list) {
        add_element(c, out, index++, val);
      } else {
        Prop *p = define_key(c, out, key);
        if (!p)
          return JS_EXCEPTION;
        p->value = val;
      }
      ws(r);
      if (take(r, close))
        return out;
    } while (take(r, ','));
    return invalid(c);
  }
  const char *words[] = {"false", "true", "null"};
  for (int i = 0; i < 3; i++) {
    size_t n = strlen(words[i]);
    if ((size_t)(r->end - r->p) >= n && !memcmp(words[i], r->p, n)) {
      r->p += n;
      return i == 2 ? JS_NULL : boolean(i);
    }
  }
  const char *start = r->p;
  take(r, '-');
  if (!take(r, '0') && !digits(r))
    return invalid(c);
  if (take(r, '.') && !digits(r))
    return invalid(c);
  if (take(r, 'e') || take(r, 'E')) {
    if (!take(r, '+'))
      take(r, '-');
    if (!digits(r))
      return invalid(c);
  }
  Buf b = {.c = c};
  append(&b, start, r->p - start);
  if (!b.p)
    return JS_EXCEPTION;
  double d = strtod(b.p, NULL);
  mem(c, b.p, 0);
  return num(d);
}
static V parse(Ctx *c, const char *p, size_t len) {
  Reader r = {c, p, p + len};
  V v = read_value(&r, 0);
  ws(&r);
  return r.p == r.end ? v : invalid(c);
}
V JS_ParseJSON(Ctx *c, const char *p, size_t len, const char *name) {
  (void)name;
  return root(parse(c, p, len));
}
// Pass every property to the reviver, the innermost first.
static V revive(Ctx *c, V reviver, V holder, Key key, int depth) {
  V v = get_key(c, holder, key);
  if (depth > JSON_DEPTH + 1)
    return JS_ThrowTypeError(c, "too deeply nested");
  if (v.tag == OBJ && !callable(v)) {
    bool list = v.o->array;
    size_t count = v.o->len;
    Key *keys = list ? NULL : own_keys(c, v, &count);
    for (size_t i = 0; i < count && !c->failed && tick(c); i++) {
      Key k = list ? index_key(c, i) : keys[i];
      V item = revive(c, reviver, v, k, depth + 1);
      if (item.tag == UNDEF)
        del(c, v, k);
      else {
        Prop *p = define_key(c, v, k);
        if (p)
          p->value = item;
      }
    }
    mem(c, keys, 0);
  }
  V args[] = {key_string(c, key), v};
  return call(c, reviver, holder, 2, args);
}
static V js_parse(Ctx *c, V self, int n, V *a) {
  (void)self;
  V s = tostring(c, n ? a[0] : JS_UNDEFINED);
  V v = s.tag == STR ? parse(c, s.o->str, s.o->len) : JS_EXCEPTION;
  if (c->failed || n < 2 || !callable(a[1]))
    return v;
  V holder = object(c, c->object_proto);
  put(c, holder, "", v);
  return c->failed ? JS_EXCEPTION : revive(c, a[1], holder, make_key(c, ""), 0);
}
static void quote(Buf *b, V text) {
  const char *s = text.o->str, *end = s + text.o->len, *plain = s;
  byte(b, '"');
  for (; s < end; s++) {
    unsigned char x = (unsigned char)*s;
    // Half of a character cannot be written as text.
    bool half = x == 0xed && end - s > 2 && (unsigned char)s[1] >= 0xa0;
    if (x >= 32 && x != '"' && x != '\\' && !half)
      continue;
    append(b, plain, (size_t)(s - plain));
    const char *esc = "\"\\\b\f\n\r\t", *p = x ? strchr(esc, x) : NULL;
    char tmp[8] = {'\\', p ? "\"\\bfnrt"[p - esc] : 0};
    if (!p)
      snprintf(tmp, sizeof tmp, "\\u%04x",
               half ? 0xd000u | (s[1] & 63u) << 6 | (s[2] & 63u) : x);
    append(b, tmp, strlen(tmp));
    s += half ? 2 : 0;
    plain = s + 1;
  }
  append(b, plain, (size_t)(end - plain));
  byte(b, '"');
}
static bool omit(V v) { return v.tag == UNDEF || callable(v); }
typedef struct {
  Buf out;
  V replacer; // a function, or undefined
  Key *only;  // the keys to write, if they were listed
  size_t only_count;
  V gap; // what each level is indented by
  Obj *path[JSON_DEPTH];
} Writer;
static void indent(Writer *w, int depth) {
  if (!w->gap.o->len)
    return;
  byte(&w->out, '\n');
  while (depth--)
    append(&w->out, w->gap.o->str, w->gap.o->len);
}
// What to write for a property, after the hooks a script may have added.
static V replaced(Writer *w, V holder, Key key, V v) {
  Ctx *c = w->out.c;
  V hook = v.tag == OBJ ? get(c, v, "toJSON") : JS_UNDEFINED;
  if (callable(hook)) {
    V name = key_string(c, key);
    v = call(c, hook, v, 1, &name);
  }
  if (w->replacer.tag != UNDEF) {
    V args[] = {key_string(c, key), v};
    v = call(c, w->replacer, holder, 2, args);
  }
  V plain = unbox(v);
  return plain.tag == NUM   ? num(tonumber(c, v))
         : plain.tag == STR ? tostring(c, v)
                            : plain;
}
static void encode(Writer *w, V v, int depth) {
  Buf *b = &w->out;
  Ctx *c = b->c;
  if (c->failed || !tick(c))
    return;
  if (v.tag == STR) {
    quote(b, v);
    return;
  }
  if (v.tag != OBJ || omit(v)) {
    bool plain = v.tag == BOOL || (v.tag == NUM && isfinite(v.n));
    V s = plain ? tostring(c, v) : str(c, "null");
    if (s.tag == STR)
      append(b, s.o->str, s.o->len);
    return;
  }
  for (int i = 0; i < depth; i++)
    if (w->path[i] == v.o) {
      JS_ThrowTypeError(c, "circular JSON");
      return;
    }
  if (depth >= JSON_DEPTH) {
    JS_ThrowTypeError(c, "too deeply nested");
    return;
  }
  w->path[depth] = v.o;
  bool list = v.o->array, comma = false;
  byte(b, list ? '[' : '{');
  size_t count = list ? v.o->len : w->only_count;
  // A getter may add or delete keys, so walk a copy.
  Key *copy = list || w->only ? NULL : own_keys(c, v, &count),
      *keys = w->only ? w->only : copy;
  for (size_t i = 0; i < count && !c->failed; i++) {
    Key key = list ? index_key(c, i) : keys[i];
    V child = replaced(w, v, key, get_key(c, v, key));
    if (!list && omit(child))
      continue;
    if (comma)
      byte(b, ',');
    comma = true;
    indent(w, depth + 1);
    V name = list ? JS_UNDEFINED : key_string(c, key);
    if (name.tag == STR) {
      quote(b, name);
      append(b, ": ", w->gap.o->len ? 2 : 1);
    }
    encode(w, child, depth + 1);
  }
  mem(c, copy, 0);
  if (comma)
    indent(w, depth);
  byte(b, list ? ']' : '}');
}
static void list_keys(Writer *w, V list) {
  Ctx *c = w->out.c;
  w->only = mem(c, NULL, (list.o->len + 1) * sizeof *w->only);
  for (size_t i = 0; w->only && i < list.o->len && !c->failed; i++) {
    V item = get_key(c, list, index_key(c, i));
    if (unbox(item).tag != STR && unbox(item).tag != NUM)
      continue;
    Key key = value_key(c, tostring(c, item));
    size_t j = 0;
    while (j < w->only_count && w->only[j].bits != key.bits)
      j++;
    w->only[j] = key;
    w->only_count += j == w->only_count;
  }
}
static V stringify(Ctx *c, V v, V replacer, V space) {
  Writer w = {.out.c = c};
  if (callable(replacer))
    w.replacer = replacer;
  else if (replacer.tag == OBJ && replacer.o->array)
    list_keys(&w, replacer);
  V width = unbox(space);
  if (width.tag == NUM) {
    double n = tonumber(c, space);
    w.gap = string(c, "          ", n >= 10 ? 10 : n >= 1 ? (size_t)n : 0);
  } else if (width.tag == STR) {
    w.gap = tostring(c, space);
    if (w.gap.tag == STR && unit_length(w.gap) > 10) {
      Units u = units(w.gap);
      w.gap = take_units(c, &u, 10);
    }
  } else
    w.gap = str(c, "");
  // The hooks see the value as a property of an object of its own.
  V holder = object(c, c->object_proto);
  put(c, holder, "", v);
  v = c->failed ? JS_EXCEPTION : replaced(&w, holder, make_key(c, ""), v);
  bool written = !c->failed && !omit(v);
  if (written)
    encode(&w, v, 0);
  mem(c, w.only, 0);
  V result = finish(&w.out);
  return written || c->failed ? result : JS_UNDEFINED;
}
V JS_JSONStringify(Ctx *c, V v, V replacer, V space) {
  c->depth++; // hooks must not collect what this call still uses
  v = stringify(c, v, replacer, space);
  c->depth--;
  return root(v);
}
static V js_stringify(Ctx *c, V self, int n, V *a) {
  (void)self;
  return stringify(c, n ? a[0] : JS_UNDEFINED, n > 1 ? a[1] : JS_UNDEFINED,
                   n > 2 ? a[2] : JS_UNDEFINED);
}
// Patterns and subjects are matched by UTF-16 unit. ASCII is used in place.
typedef struct {
  const char *bytes;
  const uint16_t *wide;
  size_t len;
} Text;
static int at(const Text *t, size_t i) {
  return t->wide ? t->wide[i] : (unsigned char)t->bytes[i];
}
static uint16_t *widen(Ctx *c, V s, size_t len) {
  uint16_t *wide = mem(c, NULL, len * sizeof *wide);
  Units u = units(s);
  for (size_t i = 0; wide && i < len; i++)
    wide[i] = (uint16_t)next_unit(&u);
  return wide;
}
static V cut(Ctx *c, const Text *t, size_t start, size_t end) {
  if (!t->wide)
    return string(c, t->bytes + start, end - start);
  size_t len = 0;
  for (size_t i = start; i < end; i++)
    len += t->wide[i] < 128 ? 1 : t->wide[i] < 2048 ? 2 : 3;
  V v = string(c, NULL, len);
  if (v.tag != STR)
    return JS_EXCEPTION;
  len = 0;
  for (size_t i = start; i < end; i++)
    len = append_char(v.o->str, len, t->wide[i]);
  v.o->len = len;
  v.o->str[len] = 0;
  return v;
}
// Instructions use absolute offsets. A fork tries the fallthrough path first.
enum {
  RX_SET,
  RX_START,
  RX_END,
  RX_BOUNDARY, // arg is whether a word boundary is wanted
  RX_SAVE,
  RX_CLEAR, // forget the captures from arg up to last
  RX_FORK,
  RX_LOOP, // a fork that rejects a turn that consumed nothing
  RX_TURN, // the end of an optional turn of the loop at arg
  RX_JUMP,
  RX_DONE,
  RX_PASS,
  RX_RUN
};
enum { MAX_CAP = 32 };
typedef struct {
  uint16_t low, high;
} Range;
typedef struct {
  int op, arg;
  size_t active;
  unsigned char bits[32]; // units below 256; the rest are in ranges
  int first, last;
  bool invert;
} Inst;
typedef struct {
  Ctx *c;
  Text pattern, text;
  size_t at;
  bool fold, global, multi, dotall;
  int count, groups, range_count, range_cap;
  unsigned steps;
  Inst *code;
  Range *ranges;
  size_t cap[2 * MAX_CAP];
} Regex;
static int look(Regex *r, size_t ahead) {
  return r->at + ahead < r->pattern.len ? at(&r->pattern, r->at + ahead) : -1;
}
static bool skip(Regex *r, int unit) {
  if (look(r, 0) != unit)
    return false;
  r->at++;
  return true;
}
static int emit(Regex *r, int op, int arg) {
  int pc = r->count++;
  r->code[pc] = (Inst){.op = op, .arg = arg};
  return pc;
}
static bool word(int x) { return x == '_' || digit(x) < 36; }
static bool line_end(int x) {
  return x == '\n' || x == '\r' || x == 0x2028 || x == 0x2029;
}
static bool listed(Regex *r, Inst *i, int x) {
  if (x < 256)
    return i->bits[x / 8] & (1 << (x % 8));
  for (int j = i->first; j < i->last; j++)
    if (r->ranges[j].low <= x && x <= r->ranges[j].high)
      return true;
  return false;
}
static bool member(Regex *r, Inst *i, int x) {
  if (x < 256)
    return i->bits[x / 8] & (1 << (x % 8));
  return listed(r, i, r->fold ? fold(x) : x) != i->invert;
}
static void include(void *regex, int low, int high) {
  Regex *r = regex;
  for (; low <= high && low < 256; low++)
    r->code[r->count - 1].bits[low / 8] |= 1 << (low % 8);
  if (low > high)
    return;
  if (r->range_count == r->range_cap) {
    int cap = r->range_cap ? r->range_cap * 2 : 8;
    Range *ranges = mem(r->c, r->ranges, (size_t)cap * sizeof *ranges);
    if (!ranges)
      return;
    r->ranges = ranges;
    r->range_cap = cap;
  }
  r->ranges[r->range_count++] = (Range){(uint16_t)low, (uint16_t)high};
}
// \s, \d, \w, their opposites, and what the dot leaves out.
static void include_class(Regex *r, int name) {
  static const Range spaces[] = {{9, 13},          {32, 32},
                                 {0xa0, 0xa0},     {0x1680, 0x1680},
                                 {0x2000, 0x200a}, {0x2028, 0x2029},
                                 {0x202f, 0x202f}, {0x205f, 0x205f},
                                 {0x3000, 0x3000}, {0xfeff, 0xfeff}},
                     digits[] = {{'0', '9'}},
                     words[] = {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}},
                     ends[] = {{10, 10}, {13, 13}, {0x2028, 0x2029}};
  const Range *list = ends;
  int count = 3, next = 0;
  if ((name | 32) == 's') {
    list = spaces;
    count = 10;
  } else if ((name | 32) == 'd') {
    list = digits;
    count = 1;
  } else if ((name | 32) == 'w') {
    list = words;
    count = 4;
  }
  bool opposite = name < 'a';
  for (int i = 0; i < count; i++) {
    if (!opposite)
      include(r, list[i].low, list[i].high);
    else if (next < list[i].low)
      include(r, next, list[i].low - 1);
    next = list[i].high + 1;
  }
  if (opposite)
    include(r, next, 0xffff);
}
static int hex_digits(Regex *r, int count) {
  int x = 0;
  for (int i = 0; i < count; i++) {
    int d = look(r, i) < 0 ? 36 : digit(look(r, i));
    if (d > 15)
      return -1;
    x = x * 16 + d;
  }
  r->at += count;
  return x;
}
enum { CLASS = 0x10000 };
// The next unit of a class or term, or CLASS after including several.
static int symbol(Regex *r) {
  if (look(r, 0) < 0)
    return -1;
  if (!skip(r, '\\'))
    return at(&r->pattern, r->at++);
  int x = look(r, 0), next = look(r, 1);
  if (x < 0 || (x >= '1' && x <= '9') ||
      (x == '0' && next >= '0' && next <= '9'))
    return -1;
  if (x == 'c' && next >= 0 && digit(next) >= 10 && digit(next) < 36) {
    r->at += 2;
    return next & 31;
  }
  if (x == 'c')
    return '\\';
  r->at++;
  if (x < 128 && strchr("sSdDwW", x)) {
    include_class(r, x);
    return CLASS;
  }
  if (x == 'x' || x == 'u') {
    int code = hex_digits(r, x == 'x' ? 2 : 4);
    return code < 0 ? x : code;
  }
  // Outside a class, expression() has already taken \b as a boundary.
  static const char names[] = "nrtfvb0";
  const char *name = x < 128 ? strchr(names, x) : NULL;
  return name ? "\n\r\t\f\v\b\0"[name - names] : x;
}
// Describe the next term in the instruction just emitted.
static bool charset(Regex *r) {
  Inst *i = &r->code[r->count - 1];
  i->first = r->range_count;
  if (skip(r, '.')) {
    if (r->dotall)
      include(r, 0, 0xffff);
    else
      include_class(r, '.');
    i->last = r->range_count;
    return true;
  }
  bool list = skip(r, '['), invert = list && skip(r, '^');
  while (!list || !skip(r, ']')) {
    int x = symbol(r), y = x;
    if (x < 0)
      return false;
    if (x != CLASS && list && look(r, 0) == '-' && look(r, 1) >= 0 &&
        look(r, 1) != ']') {
      r->at++;
      y = symbol(r);
      if (y < x || y == CLASS)
        return false;
    }
    if (x != CLASS) {
      include(r, x, y);
      if (r->fold)
        fold_range(x, y, include, r);
    }
    if (!list)
      break;
  }
  i->last = r->range_count;
  i->invert = invert;
  Inst raw = *i;
  for (int x = 0; r->fold && x < 256; x++)
    if (listed(r, &raw, fold(x)))
      i->bits[x / 8] |= 1 << (x % 8);
  for (size_t j = 0; invert && j < sizeof i->bits; j++)
    i->bits[j] ^= 255;
  return true;
}
static bool expression(Regex *r, int depth) {
  if (depth > 64)
    return false;
  int alt = emit(r, RX_PASS, 0);
  while (look(r, 0) >= 0 && look(r, 0) != ')' && look(r, 0) != '|') {
    int first = look(r, 0), second = look(r, 1);
    if (!tick(r->c) || (first && first < 128 && strchr("*+?{}", first)))
      return false;
    if (skip(r, '^')) {
      emit(r, RX_START, 0);
      continue;
    }
    if (skip(r, '$')) {
      emit(r, RX_END, 0);
      continue;
    }
    if (first == '\\' && (second == 'b' || second == 'B')) {
      emit(r, RX_BOUNDARY, second == 'b');
      r->at += 2;
      continue;
    }
    int before = emit(r, RX_PASS, 0), outside = r->groups;
    bool group = skip(r, '(');
    if (group) {
      emit(r, RX_PASS, 0);
      bool capture = !skip(r, '?');
      if (!capture && !skip(r, ':'))
        return false;
      int slot = 2 * r->groups;
      if (capture) {
        if (++r->groups > MAX_CAP)
          return false;
        emit(r, RX_SAVE, slot);
      }
      if (!expression(r, depth + 1) || !skip(r, ')'))
        return false;
      if (capture)
        emit(r, RX_SAVE, slot + 1);
    } else {
      emit(r, RX_SET, 0);
      if (!charset(r))
        return false;
    }
    int q = look(r, 0);
    if (q == '?' || q == '+' || q == '*') {
      r->at++;
      // Each turn starts without the captures of the one before.
      if (r->groups > outside) {
        Inst clear = {
            .op = RX_CLEAR, .arg = 2 * outside, .last = 2 * r->groups};
        r->code[before + 1] = clear;
      }
      if (!group && q != '?') {
        r->code[before + 1].op = RX_RUN;
        r->code[before + 1].arg = q == '+';
      } else {
        if (q == '+')
          emit(r, RX_LOOP, r->count + 2);
        if (q != '?')
          emit(r, RX_JUMP, q == '+' ? before + 1 : before);
        else if (group)
          emit(r, RX_TURN, before);
        if (q != '+')
          r->code[before] = (Inst){.op = RX_LOOP, .arg = r->count};
      }
    }
  }
  if (skip(r, '|')) {
    int jump = emit(r, RX_JUMP, 0);
    r->code[alt] = (Inst){.op = RX_FORK, .arg = r->count};
    if (!expression(r, depth + 1))
      return false;
    r->code[jump].arg = r->count;
  }
  return true;
}
static void release(Regex *r) {
  mem(r->c, r->code, 0);
  mem(r->c, r->ranges, 0);
}
static bool prepare(Regex *r, Ctx *c, V pattern, V flag_text) {
  *r = (Regex){.c = c, .groups = 1};
  if (c->failed)
    return false;
  const char *flags = flag_text.o->str;
  size_t n = unit_length(pattern);
  for (const char *f = flags; *f; f++) {
    if (strchr(f + 1, *f))
      goto bad;
    switch (*f) {
    case 'i':
      r->fold = true;
      break;
    case 'g':
      r->global = true;
      break;
    case 'm':
      r->multi = true;
      break;
    case 's':
      r->dotall = true;
      break;
    default:
      goto bad;
    }
  }
  if (n > 65535)
    goto bad;
  uint16_t *wide = n < pattern.o->len ? widen(c, pattern, n) : NULL;
  r->pattern = (Text){pattern.o->str, wide, n};
  // At most four instructions per pattern unit, plus initial branch and end.
  r->code = mem(c, NULL, (4 * n + 2) * sizeof(Inst));
  bool ok = !c->failed && expression(r, 0) && look(r, 0) < 0;
  mem(c, wide, 0);
  if (ok && !c->failed) {
    emit(r, RX_DONE, 0);
    return true;
  }
  release(r);
bad:
  if (!c->failed)
    fail(c, "SyntaxError", "invalid or unsupported RegExp");
  return false;
}
static bool boundary(Regex *r, size_t pos) {
  bool before = pos && word(at(&r->text, pos - 1));
  bool after = pos < r->text.len && word(at(&r->text, pos));
  return before != after;
}
static bool advance(Regex *r) {
  if (++r->steps == 10000000) {
    JS_ThrowInternalError(r->c, "RegExp backtracking limit");
    return false;
  }
  return tick(r->c);
}
static bool match(Regex *r, int pc, size_t pos, int depth);
// Kept apart so that only the turns of a loop need room for the old captures.
static bool match_cleared(Regex *r, int pc, size_t pos, int depth) {
  size_t old[2 * MAX_CAP],
      *cap = r->cap + r->code[pc - 1].arg,
      size = (size_t)(r->code[pc - 1].last - r->code[pc - 1].arg) * sizeof *cap;
  memcpy(old, cap, size);
  memset(cap, 255, size);
  if (match(r, pc, pos, depth))
    return true;
  memcpy(cap, old, size);
  return false;
}
static bool match(Regex *r, int pc, size_t pos, int depth) {
  if (depth > 192) {
    JS_ThrowInternalError(r->c, "RegExp nesting limit");
    return false;
  }
  while (advance(r)) {
    Inst *i = &r->code[pc++];
    switch (i->op) {
    case RX_DONE:
      r->cap[1] = pos;
      return true;
    case RX_PASS:
      break;
    case RX_START:
      if (pos && !(r->multi && line_end(at(&r->text, pos - 1))))
        return false;
      break;
    case RX_END:
      if (pos != r->text.len && !(r->multi && line_end(at(&r->text, pos))))
        return false;
      break;
    case RX_BOUNDARY:
      if (boundary(r, pos) != i->arg)
        return false;
      break;
    case RX_JUMP:
      pc = i->arg;
      break;
    case RX_SAVE: {
      size_t old = r->cap[i->arg];
      r->cap[i->arg] = pos;
      if (match(r, pc, pos, depth + 1))
        return true;
      r->cap[i->arg] = old;
      return false;
    }
    case RX_CLEAR:
      return match_cleared(r, pc, pos, depth + 1);
    case RX_FORK:
      if (match(r, pc, pos, depth + 1))
        return true;
      pc = i->arg;
      break;
    case RX_TURN:
      if (r->code[i->arg].active == pos + 1)
        return false;
      break;
    case RX_LOOP: {
      size_t active = i->active;
      if (active == pos + 1)
        return false;
      i->active = pos + 1;
      bool ok = match(r, pc, pos, depth + 1);
      i->active = active;
      if (ok)
        return true;
      pc = i->arg;
      break;
    }
    case RX_SET:
      if (pos == r->text.len || !member(r, i, at(&r->text, pos)))
        return false;
      pos++;
      break;
    case RX_RUN: {
      size_t min = pos + i->arg;
      while (pos < r->text.len && member(r, i, at(&r->text, pos))) {
        if (!advance(r))
          return false;
        pos++;
      }
      while (pos >= min) {
        if (match(r, pc, pos, depth + 1))
          return true;
        if (!pos || r->c->failed)
          break;
        pos--;
      }
      return false;
    }
    }
  }
  return false;
}
static bool find_match(Regex *r, size_t from) {
  memset(r->cap, 255, sizeof r->cap);
  for (size_t j = from; j <= r->text.len && !r->c->failed; j++) {
    r->cap[0] = j;
    if (match(r, 0, j, 0))
      return true;
  }
  return false;
}
static void push(Ctx *c, V list, V v) {
  if (c->failed || list.tag != OBJ)
    return;
  put_key(c, list, index_key(c, list.o->len), v);
}
static void captures(Regex *r, V list, int start) {
  for (int i = start; i < r->groups && !r->c->failed; i++) {
    size_t a = r->cap[i * 2], z = r->cap[i * 2 + 1];
    push(r->c, list, a == SIZE_MAX ? JS_UNDEFINED : cut(r->c, &r->text, a, z));
  }
}
static bool is_regex(V v) { return v.tag == OBJ && v.o->kind == REGEX_OBJECT; }
static bool setup(Regex *r, Ctx *c, V re, V s) {
  if (s.tag != STR || c->failed)
    return false;
  if (!is_regex(re)) {
    JS_ThrowTypeError(c, "RegExp required");
    return false;
  }
  size_t len = unit_length(s);
  // A loop over all matches comes back with the same subject each time.
  if (len < s.o->len && c->wide_owner != s.o) {
    mem(c, c->wide, 0);
    c->wide = widen(c, s, len);
    c->wide_owner = c->wide ? s.o : NULL;
  }
  if (!prepare(r, c, re.o->self, re.o->env))
    return false;
  r->text = (Text){s.o->str, len < s.o->len ? c->wide : NULL, len};
  return true;
}
V regex_split(Ctx *c, V text, V regex, uint32_t limit) {
  Regex r;
  if (!setup(&r, c, regex, text))
    return JS_EXCEPTION;
  V list = array(c);
  size_t prev = 0, from = 0;
  while (limit && from < r.text.len && find_match(&r, from)) {
    if (r.cap[0] == r.text.len)
      break;
    if (r.cap[1] == prev) {
      from++;
      continue;
    }
    push(c, list, cut(c, &r.text, prev, r.cap[0]));
    captures(&r, list, 1);
    prev = from = r.cap[1];
    if (list.tag == OBJ && list.o->len >= limit)
      break;
  }
  if (!c->failed && (r.text.len || !find_match(&r, 0)))
    push(c, list, cut(c, &r.text, prev, r.text.len));
  release(&r);
  if (list.tag == OBJ && list.o->len > limit)
    put_key(c, list, c->length, num(limit));
  return c->failed ? JS_EXCEPTION : list;
}
static V run_regex(Ctx *c, V re, int n, V *a, bool test) {
  V s = tostring(c, n ? a[0] : JS_UNDEFINED);
  Regex r;
  if (!setup(&r, c, re, s))
    return JS_EXCEPTION;
  double last = r.global ? tonumber(c, get(c, re, "lastIndex")) : 0;
  bool ok = !(last > r.text.len) && find_match(&r, last > 0 ? (size_t)last : 0);
  release(&r);
  if (r.global)
    put(c, re, "lastIndex", num(ok ? r.cap[1] : 0));
  if (c->failed)
    return JS_EXCEPTION;
  if (test)
    return boolean(ok);
  if (!ok)
    return JS_NULL;
  V list = array(c);
  captures(&r, list, 0);
  put(c, list, "index", num(r.cap[0]));
  put(c, list, "input", s);
  put(c, list, "groups", JS_UNDEFINED);
  return list;
}
static V rx_exec(Ctx *c, V self, int n, V *a) {
  return run_regex(c, self, n, a, false);
}
static V rx_test(Ctx *c, V self, int n, V *a) {
  return run_regex(c, self, n, a, true);
}
// A regular expression keeps its source as self and its flags as env.
V regex_new(Ctx *c, V source, V flags) {
  Regex r;
  if (!prepare(&r, c, source, flags))
    return JS_EXCEPTION;
  release(&r);
  V re = object(c, c->regex_proto);
  Prop *last = define(c, re, "lastIndex");
  if (!last)
    return JS_EXCEPTION;
  last->value = num(0);
  last->hidden = last->fixed = true;
  re.o->kind = REGEX_OBJECT;
  re.o->self = source;
  re.o->env = flags;
  return re;
}
// The source has to read back as a literal between slashes.
static V escape_source(Ctx *c, V s) {
  if (s.tag == STR && !s.o->len)
    return str(c, "(?:)");
  Buf b = {.c = c};
  bool list = false;
  for (size_t i = 0; s.tag == STR && i < s.o->len; i++) {
    char x = s.o->str[i];
    if (x == '\\' && i + 1 < s.o->len) {
      byte(&b, x);
      x = s.o->str[++i];
    } else if (x == '[' || x == ']')
      list = x == '[';
    else if ((x == '/' && !list) || x == '\n' || x == '\r')
      byte(&b, '\\');
    byte(&b, x == '\n' ? 'n' : x == '\r' ? 'r' : x);
  }
  return finish(&b);
}
static V js_regex(Ctx *c, V self, int n, V *a) {
  (void)self;
  bool copy = n && is_regex(a[0]);
  V p = copy                     ? a[0].o->self
        : n && a[0].tag != UNDEF ? escape_source(c, tostring(c, a[0]))
                                 : str(c, "(?:)");
  V f = n > 1 && a[1].tag != UNDEF ? tostring(c, a[1])
        : copy                     ? a[0].o->env
                                   : str(c, "");
  return p.tag == STR && f.tag == STR ? regex_new(c, p, f) : JS_EXCEPTION;
}
static V rx_source(Ctx *c, V self, int n, V *a) {
  (void)n;
  (void)a;
  return is_regex(self) ? self.o->self
                        : JS_ThrowTypeError(c, "RegExp required");
}
static V rx_flags(Ctx *c, V self, int n, V *a) {
  (void)n;
  (void)a;
  if (!is_regex(self))
    return JS_ThrowTypeError(c, "RegExp required");
  char text[8], *out = text;
  for (const char *f = "gims"; *f; f++)
    if (strchr(self.o->env.o->str, *f))
      *out++ = *f;
  return string(c, text, (size_t)(out - text));
}
static V rx_string(Ctx *c, V self, int n, V *a) {
  V source = rx_source(c, self, n, a), flags = rx_flags(c, self, n, a);
  Buf b = {.c = c};
  byte(&b, '/');
  if (source.tag == STR)
    append(&b, source.o->str, source.o->len);
  byte(&b, '/');
  if (flags.tag == STR)
    append(&b, flags.o->str, flags.o->len);
  return finish(&b);
}
#define FLAG(name, letter)                                                     \
  static V rx_##name(Ctx *c, V self, int n, V *a) {                            \
    (void)n;                                                                   \
    (void)a;                                                                   \
    return is_regex(self) ? boolean(strchr(self.o->env.o->str, letter))        \
                          : JS_ThrowTypeError(c, "RegExp required");           \
  }
FLAG(global, 'g')
FLAG(ignoreCase, 'i')
FLAG(multiline, 'm')
FLAG(dotAll, 's')
FLAG(sticky, 'y')
FLAG(unicode, 'u')
static void getter(Ctx *c, const char *name, Native fn) {
  V get = native(c, fn, name, 0);
  Prop *p = define(c, c->regex_proto, name);
  if (p) {
    p->get = get;
    p->hidden = p->accessor = true;
  }
}
void codecs(Ctx *c) {
  V json = object(c, c->object_proto);
  if (json.tag == OBJ)
    json.o->kind = JSON_OBJECT;
  install(c, json, "parse", native(c, js_parse, "parse", 2));
  install(c, json, "stringify", native(c, js_stringify, "stringify", 3));
  install(c, c->global, "JSON", json);
  V regex = native(c, js_regex, "RegExp", 2), proto = c->regex_proto;
  install(c, c->global, "RegExp", regex);
  install(c, regex, "prototype", proto);
  install(c, proto, "constructor", regex);
  install(c, proto, "exec", native(c, rx_exec, "exec", 1));
  install(c, proto, "test", native(c, rx_test, "test", 1));
  install(c, proto, "toString", native(c, rx_string, "toString", 0));
  getter(c, "source", rx_source);
  getter(c, "flags", rx_flags);
  getter(c, "global", rx_global);
  getter(c, "ignoreCase", rx_ignoreCase);
  getter(c, "multiline", rx_multiline);
  getter(c, "dotAll", rx_dotAll);
  getter(c, "sticky", rx_sticky);
  getter(c, "unicode", rx_unicode);
}
