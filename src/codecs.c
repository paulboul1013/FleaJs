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
  memcpy(b->p + b->len, s, n);
  b->len += n;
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
static void utf8(Buf *b, int x) {
  if (x < 128) {
    byte(b, (char)x);
    return;
  }
  if (x >= 65536) {
    byte(b, 240 | (x >> 18));
    byte(b, 128 | ((x >> 12) & 63));
  } else if (x >= 2048)
    byte(b, 224 | (x >> 12));
  if (x >= 2048)
    byte(b, 128 | ((x >> 6) & 63));
  else
    byte(b, 192 | (x >> 6));
  byte(b, 128 | (x & 63));
}
static V read_string(Reader *r) {
  Buf b = {.c = r->c};
  while (!r->c->failed && peek(r) >= 32) {
    if (take(r, '"'))
      return finish(&b);
    if (!take(r, '\\')) {
      byte(&b, *r->p++);
      continue;
    }
    if (take(r, 'u')) {
      int x = hex4(r);
      if (x < 0)
        break;
      if (x >= 0xd800 && x <= 0xdbff) {
        if (!take(r, '\\') || !take(r, 'u'))
          break;
        int y = hex4(r);
        if (y < 0xdc00 || y > 0xdfff)
          break;
        x = 65536 + (x - 0xd800) * 1024 + y - 0xdc00;
      } else if (x >= 0xdc00 && x <= 0xdfff)
        break;
      utf8(&b, x);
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
        put_key(c, out, index_key(c, index++), val);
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
static V js_parse(Ctx *c, V self, int n, V *a) {
  (void)self;
  V s = tostring(c, n ? a[0] : JS_UNDEFINED);
  return s.tag == STR ? parse(c, s.o->str, s.o->len) : JS_EXCEPTION;
}
static void quote(Buf *b, const char *s, size_t n) {
  byte(b, '"');
  for (size_t i = 0; i < n; i++) {
    unsigned char x = s[i];
    const char *esc = "\"\\\b\f\n\r\t";
    const char *p = x ? strchr(esc, x) : NULL;
    if (p) {
      byte(b, '\\');
      byte(b, "\"\\bfnrt"[p - esc]);
    } else if (x < 32) {
      char tmp[7];
      snprintf(tmp, sizeof tmp, "\\u%04x", x);
      append(b, tmp, 6);
    } else
      byte(b, x);
  }
  byte(b, '"');
}
static bool omit(V v) {
  return v.tag == UNDEF || (v.tag == OBJ && (v.o->native || v.o->code));
}
static void encode(Buf *b, V v, Obj **path, int depth) {
  Ctx *c = b->c;
  if (c->failed || !tick(c))
    return;
  if (v.tag == STR) {
    quote(b, v.o->str, v.o->len);
    return;
  }
  if (v.tag == OBJ && !omit(v)) {
    for (int i = 0; i < depth; i++)
      if (path[i] == v.o) {
        JS_ThrowTypeError(c, "circular JSON");
        return;
      }
    if (depth >= JSON_DEPTH) {
      JS_ThrowTypeError(c, "too deeply nested");
      return;
    }
    path[depth] = v.o;
    bool list = v.o->array;
    byte(b, list ? '[' : '{');
    size_t count = v.o->len;
    // A getter may add or delete keys, so walk a copy.
    Key *keys = list ? NULL : own_keys(c, v, &count);
    bool comma = false;
    for (size_t i = 0; i < count && !c->failed; i++) {
      Key key = list ? index_key(c, i) : keys[i];
      size_t mark = b->len;
      if (comma)
        byte(b, ',');
      if (!list) {
        if (is_index(key)) {
          char buf[KEY_CHARS];
          const char *digits = key_chars(key, buf);
          quote(b, digits, strlen(digits));
        } else {
          V text = key_string(c, key);
          if (text.tag != STR)
            break;
          quote(b, text.o->str, text.o->len);
        }
        byte(b, ':');
      }
      V child = get_key(c, v, key);
      if (!list && omit(child)) {
        b->len = mark;
        continue;
      }
      comma = true;
      encode(b, child, path, depth + 1);
    }
    mem(c, keys, 0);
    byte(b, list ? ']' : '}');
    return;
  }
  if (v.tag == BOOL || (v.tag == NUM && isfinite(v.n))) {
    V s = tostring(c, v);
    if (s.tag == STR)
      append(b, s.o->str, s.o->len);
  } else
    append(b, "null", 4);
}
static V stringify(Ctx *c, V v) {
  if (omit(v))
    return JS_UNDEFINED;
  Buf b = {.c = c};
  Obj *path[JSON_DEPTH];
  encode(&b, v, path, 0);
  return finish(&b);
}
V JS_JSONStringify(Ctx *c, V v, V replacer, V space) {
  (void)replacer;
  (void)space;
  c->depth++; // getters must not collect what this call still uses
  v = stringify(c, v);
  c->depth--;
  return root(v);
}
static V js_stringify(Ctx *c, V self, int n, V *a) {
  (void)self;
  return stringify(c, n ? a[0] : JS_UNDEFINED);
}
// Instructions use absolute offsets. A fork tries the fallthrough path first.
enum {
  RX_SET,
  RX_START,
  RX_END,
  RX_BOUNDARY, // arg is whether a word boundary is wanted
  RX_SAVE,
  RX_FORK,
  RX_JUMP,
  RX_DONE,
  RX_PASS,
  RX_RUN
};
enum { MAX_CAP = 32 };
typedef struct {
  int op, arg;
  size_t active;
  unsigned char bits[32];
} Inst;
typedef struct {
  Ctx *c;
  Reader pattern;
  bool fold, global, multi, dotall;
  int count, groups;
  unsigned steps;
  Inst *code;
  const char *text;
  size_t len, cap[2 * MAX_CAP];
} Regex;
static int emit(Regex *r, int op, int arg) {
  int pc = r->count++;
  r->code[pc] = (Inst){.op = op, .arg = arg};
  return pc;
}
static bool member(Inst *i, int x) { return i->bits[x / 8] & (1 << (x % 8)); }
static bool word(int x) { return isalnum(x) || x == '_'; }
static void include_char(Inst *i, unsigned char x) {
  i->bits[x / 8] |= 1 << (x % 8);
}
static void add_char(Regex *r, Inst *i, int x) {
  include_char(i, x);
  if (r->fold) {
    include_char(i, tolower(x));
    include_char(i, toupper(x));
  }
}
static int symbol(Reader *p, Inst *i) {
  if (peek(p) < 0)
    return -1;
  if (!take(p, '\\'))
    return (unsigned char)*p->p++;
  int x = peek(p);
  if (x <= 0 || isdigit(x))
    return -1;
  p->p++;
  if (strchr("sSdDwW", x)) {
    for (int j = 0; j < 256; j++) {
      bool yes = tolower(x) == 's'   ? !!isspace(j)
                 : tolower(x) == 'd' ? !!isdigit(j)
                                     : word(j);
      if (yes != !!isupper(x))
        include_char(i, j);
    }
    return 256;
  }
  // Outside a class, expression() has already taken \b as a boundary.
  const char *esc = "nrtfvb";
  const char *q = strchr(esc, x);
  return q ? "\n\r\t\f\v\b"[q - esc] : x;
}
static bool charset(Regex *r, Inst *i) {
  Reader *p = &r->pattern;
  if (take(p, '.')) {
    for (int j = 0; j < 256; j++)
      if (r->dotall || (j != '\n' && j != '\r'))
        include_char(i, j);
    return true;
  }
  bool list = take(p, '['), invert = list && take(p, '^');
  while (!list || !take(p, ']')) {
    int x = symbol(p, i);
    if (x < 0)
      return false;
    if (x != 256) {
      int y = x;
      if (list && peek(p) == '-' && p->end - p->p > 1 && p->p[1] != ']') {
        p->p++;
        y = symbol(p, i);
        if (y < x || y == 256)
          return false;
      }
      for (; x <= y; x++)
        add_char(r, i, x);
    }
    if (!list)
      break;
  }
  if (invert)
    for (size_t j = 0; j < sizeof i->bits; j++)
      i->bits[j] ^= 255;
  return true;
}
static bool expression(Regex *r, int depth) {
  Reader *p = &r->pattern;
  if (depth > 64)
    return false;
  int alt = emit(r, RX_PASS, 0);
  while (peek(p) >= 0 && peek(p) != ')' && peek(p) != '|') {
    if (!tick(r->c) || strchr("*+?{}", peek(p)))
      return false;
    if (take(p, '^')) {
      emit(r, RX_START, 0);
      continue;
    }
    if (take(p, '$')) {
      emit(r, RX_END, 0);
      continue;
    }
    if (peek(p) == '\\' && p->end - p->p > 1 &&
        (p->p[1] == 'b' || p->p[1] == 'B')) {
      emit(r, RX_BOUNDARY, p->p[1] == 'b');
      p->p += 2;
      continue;
    }
    int before = emit(r, RX_PASS, 0);
    bool group = take(p, '(');
    if (group) {
      bool capture = !take(p, '?');
      if (!capture && !take(p, ':'))
        return false;
      int slot = 2 * r->groups;
      if (capture) {
        if (++r->groups > MAX_CAP)
          return false;
        emit(r, RX_SAVE, slot);
      }
      if (!expression(r, depth + 1) || !take(p, ')'))
        return false;
      if (capture)
        emit(r, RX_SAVE, slot + 1);
    } else {
      int set = emit(r, RX_SET, 0);
      if (!charset(r, &r->code[set]))
        return false;
    }
    int q = peek(p);
    if (q == '?' || q == '+' || q == '*') {
      p->p++;
      if (!group && q != '?') {
        r->code[before + 1].op = RX_RUN;
        r->code[before + 1].arg = q == '+';
      } else {
        if (q == '+')
          emit(r, RX_FORK, r->count + 2);
        if (q != '?')
          emit(r, RX_JUMP, q == '+' ? before + 1 : before);
        if (q != '+')
          r->code[before] = (Inst){.op = RX_FORK, .arg = r->count};
      }
    }
  }
  if (take(p, '|')) {
    int jump = emit(r, RX_JUMP, 0);
    r->code[alt] = (Inst){.op = RX_FORK, .arg = r->count};
    if (!expression(r, depth + 1))
      return false;
    r->code[jump].arg = r->count;
  }
  return true;
}
static bool prepare(Regex *r, Ctx *c, const char *pat, const char *flags) {
  size_t n = strlen(pat);
  *r = (Regex){.c = c, .pattern = {c, pat, pat + n}, .groups = 1};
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
  // At most four instructions per pattern byte, plus initial branch and end.
  r->code = mem(c, NULL, (4 * n + 2) * sizeof(Inst));
  if (!r->code)
    return false;
  if (!expression(r, 0) || peek(&r->pattern) >= 0) {
    mem(c, r->code, 0);
    goto bad;
  }
  emit(r, RX_DONE, 0);
  return true;
bad:
  if (!c->failed)
    fail(c, "SyntaxError", "invalid or unsupported RegExp");
  return false;
}
static bool newline(char x) { return x == '\r' || x == '\n'; }
static bool boundary(Regex *r, size_t pos) {
  bool before = pos && word((unsigned char)r->text[pos - 1]);
  bool after = pos < r->len && word((unsigned char)r->text[pos]);
  return before != after;
}
static bool advance(Regex *r) {
  if (++r->steps == 10000000) {
    JS_ThrowInternalError(r->c, "RegExp backtracking limit");
    return false;
  }
  return tick(r->c);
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
      if (pos && !(r->multi && newline(r->text[pos - 1])))
        return false;
      break;
    case RX_END:
      if (pos != r->len && !(r->multi && newline(r->text[pos])))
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
    case RX_FORK: {
      // Re-entering this fork without consuming input would loop forever.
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
      if (pos == r->len || !member(i, (unsigned char)r->text[pos]))
        return false;
      pos++;
      break;
    case RX_RUN: {
      size_t min = pos + i->arg;
      while (pos < r->len && member(i, (unsigned char)r->text[pos])) {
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
  for (size_t j = from; j <= r->len && !r->c->failed; j++) {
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
    push(r->c, list,
         a == SIZE_MAX ? JS_UNDEFINED : string(r->c, r->text + a, z - a));
  }
}
static bool setup(Regex *r, Ctx *c, V re, V s) {
  if (s.tag != STR || c->failed)
    return false;
  V pat = get(c, re, "source"), flags = get(c, re, "flags");
  if (c->failed)
    return false;
  if (pat.tag != STR || flags.tag != STR) {
    JS_ThrowTypeError(c, "RegExp required");
    return false;
  }
  if (!prepare(r, c, pat.o->str, flags.o->str))
    return false;
  r->text = s.o->str;
  r->len = s.o->len;
  return true;
}
V regex_split(Ctx *c, V text, V regex, uint32_t limit) {
  Regex r;
  if (!setup(&r, c, regex, text))
    return JS_EXCEPTION;
  V list = array(c);
  size_t prev = 0, from = 0;
  while (limit && from < r.len && find_match(&r, from)) {
    if (r.cap[0] == r.len)
      break;
    if (r.cap[1] == prev) {
      from++;
      continue;
    }
    push(c, list, string(c, r.text + prev, r.cap[0] - prev));
    captures(&r, list, 1);
    prev = from = r.cap[1];
    if (list.tag == OBJ && list.o->len >= limit)
      break;
  }
  if (!c->failed && (r.len || !find_match(&r, 0)))
    push(c, list, string(c, r.text + prev, r.len - prev));
  mem(c, r.code, 0);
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
  bool ok = !(last > r.len) && find_match(&r, last > 0 ? (size_t)last : 0);
  mem(c, r.code, 0);
  if (c->failed)
    return JS_EXCEPTION;
  if (r.global)
    put(c, re, "lastIndex", num(ok ? r.cap[1] : 0));
  if (test)
    return boolean(ok);
  if (!ok)
    return JS_NULL;
  V list = array(c);
  captures(&r, list, 0);
  put(c, list, "index", num(r.cap[0]));
  put(c, list, "input", s);
  return list;
}
static V rx_exec(Ctx *c, V self, int n, V *a) {
  return run_regex(c, self, n, a, false);
}
static V rx_test(Ctx *c, V self, int n, V *a) {
  return run_regex(c, self, n, a, true);
}
V regex_new(Ctx *c, const char *pat, const char *flags) {
  Regex r;
  if (!prepare(&r, c, pat, flags))
    return JS_EXCEPTION;
  mem(c, r.code, 0);
  V re = object(c, c->object_proto);
  put(c, re, "source", str(c, pat));
  put(c, re, "flags", str(c, flags));
  put(c, re, "global", boolean(r.global));
  put(c, re, "lastIndex", num(0));
  put(c, re, "exec", native(c, rx_exec, "exec"));
  put(c, re, "test", native(c, rx_test, "test"));
  if (re.tag == OBJ)
    for (int i = 0; i < re.o->count; i++)
      re.o->props[i].hidden = true;
  return re;
}
static V js_regex(Ctx *c, V self, int n, V *a) {
  (void)self;
  V p = n && a[0].tag != UNDEF ? tostring(c, a[0]) : str(c, "");
  V f = n > 1 && a[1].tag != UNDEF ? tostring(c, a[1]) : str(c, "");
  return p.tag == STR && f.tag == STR ? regex_new(c, p.o->str, f.o->str)
                                      : JS_EXCEPTION;
}
void codecs(Ctx *c) {
  V json = object(c, c->object_proto);
  put(c, json, "parse", native(c, js_parse, "parse"));
  put(c, json, "stringify", native(c, js_stringify, "stringify"));
  put(c, c->global, "JSON", json);
  put(c, c->global, "RegExp", native(c, js_regex, "RegExp"));
}
