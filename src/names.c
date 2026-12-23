#include "internal.h"
#include <stdio.h>
#include <string.h>

static size_t index_of(const char *s) {
  if (!*s || (*s == '0' && s[1]))
    return SIZE_MAX;
  uint64_t n = 0;
  while (*s) {
    if (*s < '0' || *s > '9')
      return SIZE_MAX;
    n = n * 10 + (*s++ - '0');
    if (n >= UINT32_MAX)
      return SIZE_MAX;
  }
  return (size_t)n;
}
static unsigned hash(const char *s, size_t n) {
  unsigned h = 2166136261u;
  while (n--)
    h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}
// The slot holding this text, or the empty one where it belongs.
static Obj **find(Ctx *c, const char *s, size_t n, unsigned h) {
  size_t mask = c->name_cap - 1, i = h & mask;
  for (Obj *o; (o = c->names[i]); i = (i + 1) & mask)
    if (o->hash == h && o->len == n && !memcmp(o->str, s, n))
      break;
  return c->names + i;
}
static void place(Ctx *c, Obj *name) {
  size_t mask = c->name_cap - 1, i = name->hash & mask;
  while (c->names[i])
    i = (i + 1) & mask;
  c->names[i] = name;
}
static bool grow(Ctx *c) {
  size_t count = c->name_cap, cap = count ? count * 2 : 64;
  Obj **old = c->names, **names = mem(c, NULL, cap * sizeof *names);
  if (!names)
    return false;
  memset(names, 0, cap * sizeof *names);
  c->names = names;
  c->name_cap = cap;
  for (size_t i = 0; i < count; i++)
    if (old[i])
      place(c, old[i]);
  mem(c, old, 0);
  return true;
}
// Collection drops names that nothing else uses, so the table is rebuilt from
// the survivors, linked through gray. This must not allocate.
void keep_names(Ctx *c, Obj *live, size_t count) {
  size_t cap = c->name_cap;
  if (!cap)
    return;
  while (cap > 64 && count * 4 <= cap / 2 * 3)
    cap /= 2;
  if (cap < c->name_cap) {
    c->names = mem(c, c->names, cap * sizeof *c->names);
    c->name_cap = cap;
  }
  memset(c->names, 0, cap * sizeof *c->names);
  c->name_count = count;
  for (; live; live = live->gray)
    place(c, live);
}
// Share the text, making fresh its name if the text is new.
static Obj *share(Ctx *c, const char *s, size_t n, Obj *fresh) {
  unsigned h = hash(s, n);
  Obj *name = c->name_cap ? *find(c, s, n, h) : NULL;
  if (name)
    return name;
  if ((c->name_count + 1) * 4 > c->name_cap * 3 && !grow(c))
    return NULL;
  if (!fresh) {
    V v = string(c, s, n);
    if (v.tag != STR)
      return NULL;
    fresh = v.o;
  }
  fresh->interned = true;
  fresh->hash = h;
  c->name_count++;
  return *find(c, s, n, h) = fresh;
}
Obj *intern(Ctx *c, const char *s, size_t n) { return share(c, s, n, NULL); }

Key index_key(Ctx *c, size_t i) {
  if (i < UINT32_MAX)
    return (Key){(uint64_t)i << 1 | 1};
  char buf[32];
  return name_key(intern(c, buf, (size_t)snprintf(buf, sizeof buf, "%zu", i)));
}
Key find_key(Ctx *c, const char *s) {
  size_t i = index_of(s), n = strlen(s);
  if (i != SIZE_MAX)
    return index_key(c, i);
  return name_key(c->name_cap ? *find(c, s, n, hash(s, n)) : NULL);
}
Key make_key(Ctx *c, const char *s) {
  size_t i = index_of(s);
  return i != SIZE_MAX ? index_key(c, i) : name_key(intern(c, s, strlen(s)));
}
// Names and native APIs use NUL-terminated text. Reserve the modified UTF-8
// encoding of U+0000 so a JS key can contain that code unit.
static V encode_nul(Ctx *c, V text) {
  size_t n = text.o->len;
  for (size_t i = 0; i < text.o->len; i++)
    if (!text.o->str[i])
      n++;
  V encoded = string(c, NULL, n);
  if (encoded.tag != STR)
    return JS_EXCEPTION;
  char *out = encoded.o->str;
  for (size_t i = 0; i < text.o->len; i++) {
    if (text.o->str[i])
      *out++ = text.o->str[i];
    else {
      *out++ = (char)0xc0;
      *out++ = (char)0x80;
    }
  }
  return encoded;
}
Key value_key(Ctx *c, V v) {
  if (v.tag == NUM && v.n >= 0 && v.n < UINT32_MAX && v.n == (uint32_t)v.n)
    return index_key(c, (size_t)v.n);
  if (v.tag != STR)
    v = tostring(c, v);
  if (v.tag == STR && v.o->interned)
    return name_key(v.o);
  if (v.tag == STR && memchr(v.o->str, 0, v.o->len))
    v = encode_nul(c, v);
  if (v.tag != STR)
    return NO_KEY;
  size_t i = index_of(v.o->str);
  return i != SIZE_MAX ? index_key(c, i)
                       : name_key(share(c, v.o->str, v.o->len, v.o));
}
const char *key_chars(Key key, char buf[KEY_CHARS]) {
  if (!is_index(key))
    return key_name(key)->str;
  snprintf(buf, KEY_CHARS, "%u", key_index(key));
  return buf;
}
V key_string(Ctx *c, Key key) {
  char buf[KEY_CHARS];
  const char *s = key_chars(key, buf);
  if (is_index(key))
    return str(c, s);
  if (!strstr(s, "\xc0\x80"))
    return (V){.tag = STR, .o = key_name(key)};
  V v = str(c, s);
  if (v.tag != STR)
    return JS_EXCEPTION;
  char *out = v.o->str;
  while (*s) {
    if ((unsigned char)s[0] == 0xc0 && (unsigned char)s[1] == 0x80) {
      *out++ = 0;
      s += 2;
    } else
      *out++ = *s++;
  }
  v.o->len = (size_t)(out - v.o->str);
  *out = 0;
  return v;
}
