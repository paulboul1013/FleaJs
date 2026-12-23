#include "internal.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static V allocate(Ctx *c, V proto, size_t extra) {
  if (c->failed)
    return JS_EXCEPTION;
  Obj *o = mem(c, NULL, sizeof *o + extra);
  if (!o)
    return JS_EXCEPTION;
  *o = (Obj){.proto = proto, .next = c->objects};
  c->objects = o;
  return (V){.tag = OBJ, .o = o};
}
V object(Ctx *c, V proto) { return allocate(c, proto, 0); }
V string(Ctx *c, const char *s, size_t n) {
  if (n >= SIZE_MAX - sizeof(Obj))
    return JS_ThrowOutOfMemory(c);
  V v = allocate(c, c->string_proto, n + 1);
  if (v.tag != OBJ)
    return JS_EXCEPTION;
  v.o->str = (char *)(v.o + 1);
  if (n && s)
    memcpy(v.o->str, s, n);
  v.o->str[n] = 0;
  v.o->len = n;
  v.tag = STR;
  return v;
}
V str(Ctx *c, const char *s) { return string(c, s, strlen(s)); }
Units units(V s) {
  const unsigned char *p = (const unsigned char *)s.o->str;
  return (Units){p, p + s.o->len, 0};
}

// Accept WTF-8 for lone surrogates produced by indexing or slicing.
int next_unit(Units *u) {
  if (u->low) {
    int low = u->low;
    u->low = 0;
    return low;
  }
  if (u->p == u->end)
    return -1;
  int lead = *u->p++;
  if (lead < 128)
    return lead;
  if (lead < 0xc2 || lead > 0xf4)
    return 0xfffd;
  int count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
  int cp = lead & (63 >> count);
  for (int i = 0; i < count; i++) {
    if (u->p == u->end || (*u->p & 0xc0) != 0x80)
      return 0xfffd;
    cp = (cp << 6) | (*u->p++ & 63);
  }
  if ((count == 2 && cp < 0x800) || (count == 3 && cp < 0x10000) ||
      cp > 0x10ffff)
    return 0xfffd;
  if (cp < 0x10000)
    return cp;
  cp -= 0x10000;
  u->low = 0xdc00 + (cp & 1023);
  return 0xd800 + (cp >> 10);
}

size_t unit_length(V s) {
  Units u = units(s);
  size_t len = 0;
  while (next_unit(&u) >= 0)
    len++;
  return len;
}

int string_compare(V a, V b) {
  Units left = units(a), right = units(b);
  for (;;) {
    int x = next_unit(&left), y = next_unit(&right);
    if (x != y || x < 0)
      return x - y;
  }
}

static void surrogate(char *p, int unit) {
  p[0] = (char)0xed;
  p[1] = (char)(0x80 | ((unit >> 6) & 63));
  p[2] = (char)(0x80 | (unit & 63));
}

V take_units(Ctx *c, Units *u, size_t count) {
  if (!count)
    return str(c, "");
  Units start = *u;
  int last = -1;
  for (size_t i = 0; i < count; i++) {
    last = next_unit(u);
    if (last < 0)
      return JS_UNDEFINED;
  }
  // Copy intact UTF-8, encoding only the halves cut by either boundary.
  size_t len = (size_t)(u->p - start.p) - (u->low ? 4 : 0);
  size_t prefix = start.low ? 3 : 0;
  V result = string(c, NULL, prefix + len + (u->low ? 3 : 0));
  if (result.tag == STR) {
    char *p = result.o->str;
    if (prefix)
      surrogate(p, start.low);
    memcpy(p + prefix, start.p, len);
    if (u->low)
      surrogate(p + prefix + len, last);
  }
  return result;
}

V array(Ctx *c) {
  V v = object(c, c->array_proto);
  if (v.tag != OBJ)
    return JS_EXCEPTION;
  v.o->array = true;
  return v;
}
V native(Ctx *c, Native fn, const char *name) {
  V v = object(c, c->function_proto);
  if (v.tag == OBJ) {
    v.o->native = fn;
    put(c, v, "name", str(c, name));
  }
  return c->failed ? JS_EXCEPTION : v;
}
static unsigned hash(const char *s) {
  unsigned h = 2166136261u;
  while (*s)
    h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}
static int slot(Obj *o, const char *s) {
  unsigned mask = (unsigned)o->cap * 2 - 1, i = hash(s) & mask;
  while (o->slots[i] && strcmp(o->props[o->slots[i] - 1].key, s))
    i = (i + 1) & mask;
  return (int)i;
}
static void index_props(Obj *o) {
  if (!o->slots)
    return;
  memset(o->slots, 0, 2 * (size_t)o->cap * sizeof(int));
  for (int i = 0; i < o->count; i++)
    o->slots[slot(o, o->props[i].key)] = i + 1;
}
Prop *own(V v, const char *key) {
  if (v.tag != OBJ)
    return NULL;
  Obj *o = v.o;
  if (o->slots) {
    int i = o->slots[slot(o, key)];
    return i ? o->props + i - 1 : NULL;
  }
  for (int i = 0; i < o->count; i++)
    if (!strcmp(o->props[i].key, key))
      return o->props + i;
  return NULL;
}
Prop *define(Ctx *c, V v, const char *key) {
  if (c->failed || v.tag != OBJ)
    return NULL;
  Prop *p = own(v, key);
  if (p)
    return p;
  Obj *o = v.o;
  if (o->count == o->cap) {
    if (o->cap >= 1 << 26) {
      JS_ThrowOutOfMemory(c);
      return NULL;
    }
    int cap = o->cap ? o->cap * 2 : 1;
    Prop *props = mem(c, o->props, (size_t)cap * sizeof *props);
    if (!props)
      return NULL;
    o->props = props;
    if (cap >= 16) {
      int *slots = mem(c, o->slots, (size_t)cap * 2 * sizeof *slots);
      if (!slots)
        return NULL;
      o->slots = slots;
    }
    o->cap = cap;
    index_props(o);
  }
  char *s = mem(c, NULL, strlen(key) + 1);
  if (!s)
    return NULL;
  strcpy(s, key);
  p = o->props + o->count++;
  *p = (Prop){.key = s};
  if (o->slots)
    o->slots[slot(o, key)] = o->count;
  return p;
}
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
static V prototype(Ctx *c, V v) {
  switch (v.tag) {
  case STR:
    return c->string_proto;
  case NUM:
    return c->number_proto;
  case BOOL:
    return c->bool_proto;
  case OBJ:
    return v.o->proto;
  default:
    return JS_NULL;
  }
}
Prop *lookup(Ctx *c, V v, const char *key) {
  for (int n = 0; n < 512 && v.tag != NIL; n++, v = prototype(c, v)) {
    Prop *p = own(v, key);
    if (p)
      return p;
  }
  return NULL;
}
V get(Ctx *c, V v, const char *key) {
  if (c->failed)
    return JS_EXCEPTION;
  if (v.tag == UNDEF || v.tag == NIL)
    return JS_ThrowTypeError(c, "cannot read '%s' from %s", key,
                             v.tag == NIL ? "null" : "undefined");
  if ((v.tag == STR || (v.tag == OBJ && v.o->array)) && !strcmp(key, "length"))
    return num((double)(v.tag == STR ? unit_length(v) : v.o->len));
  if (v.tag == STR) {
    size_t i = index_of(key);
    if (i < v.o->len) {
      Units u = units(v);
      while (i && next_unit(&u) >= 0)
        i--;
      V part = take_units(c, &u, 1);
      if (part.tag != UNDEF)
        return part;
    }
  }
  Prop *p = lookup(c, v, key);
  if (!p)
    return JS_UNDEFINED;
  if (p->get.tag == OBJ)
    return call(c, p->get, v, 0, NULL);
  return p->value;
}
int del(Ctx *c, V v, const char *key) {
  Prop *p = own(v, key);
  if (!p)
    return 1;
  Obj *o = v.o;
  if (o->slots && equal(v, c->global)) {
    // Close the probe cluster before moving the last entry into the hole.
    unsigned i = (unsigned)slot(o, key), mask = (unsigned)o->cap * 2 - 1;
    o->slots[i] = 0;
    for (i = (i + 1) & mask; o->slots[i]; i = (i + 1) & mask) {
      int entry = o->slots[i];
      o->slots[i] = 0;
      o->slots[slot(o, o->props[entry - 1].key)] = entry;
    }
    mem(c, p->key, 0);
    if (p != &o->props[--o->count]) {
      *p = o->props[o->count];
      o->slots[slot(o, p->key)] = (int)(p - o->props) + 1;
    }
  } else {
    mem(c, p->key, 0);
    o->count--;
    memmove(p, p + 1, (size_t)(o->props + o->count - p) * sizeof *p);
    index_props(o);
  }
  return 1;
}
int put(Ctx *c, V v, const char *key, V x) {
  if (c->failed || x.tag == EXC)
    return -1;
  if (v.tag != OBJ) {
    JS_ThrowTypeError(c, "cannot set '%s' on primitive", key);
    return -1;
  }
  Obj *o = v.o;
  Prop *p = lookup(c, v, key);
  if (p && p->set.tag == OBJ) {
    call(c, p->set, v, 1, &x);
    return c->failed ? -1 : 1;
  }
  if (p && p->constant) {
    JS_ThrowTypeError(c, "assignment to constant '%s'", key);
    return -1;
  }
  if (o->array && !strcmp(key, "length")) {
    double n = tonumber(c, x);
    if (!isfinite(n) || n < 0 || n > UINT32_MAX || floor(n) != n) {
      fail(c, "RangeError", "invalid array length");
      return -1;
    }
    if (n < o->len) {
      int j = 0;
      for (int i = 0; i < o->count; i++) {
        size_t k = index_of(o->props[i].key);
        if (k != SIZE_MAX && k >= n)
          mem(c, o->props[i].key, 0);
        else
          o->props[j++] = o->props[i];
      }
      o->count = j;
      index_props(o);
    }
    o->len = (size_t)n;
    return 1;
  }
  p = define(c, v, key);
  if (!p)
    return -1;
  p->value = x;
  if (o->array) {
    size_t i = index_of(key);
    if (i != SIZE_MAX && i >= o->len)
      o->len = i + 1;
  }
  return 1;
}
bool truth(V x) {
  switch (x.tag) {
  case NUM:
  case BOOL:
    return x.n != 0 && !isnan(x.n);
  case STR:
    return x.o->len != 0;
  case OBJ:
    return true;
  default:
    return false;
  }
}
bool equal(V a, V b) {
  if (a.tag != b.tag)
    return false;
  switch (a.tag) {
  case NUM:
  case BOOL:
    return a.n == b.n;
  case OBJ:
    return a.o == b.o;
  case STR:
    // Equal strings may still differ in bytes, as surrogate halves can.
    return a.o == b.o ||
           (a.o->len == b.o->len && !memcmp(a.o->str, b.o->str, a.o->len)) ||
           string_compare(a, b) == 0;
  default:
    return true;
  }
}
V tostring(Ctx *c, V v) {
  if (c->failed)
    return JS_EXCEPTION;
  switch (v.tag) {
  case STR:
    return v;
  case NUM: {
    if (isnan(v.n))
      return str(c, "NaN");
    if (isinf(v.n))
      return str(c, v.n < 0 ? "-Infinity" : "Infinity");
    if (v.n == 0)
      return str(c, "0");
    char buf[64];
    if (fabs(v.n) < 1e21 && trunc(v.n) == v.n)
      snprintf(buf, sizeof buf, "%.0f", v.n);
    else {
      snprintf(buf, sizeof buf, "%.15g", v.n);
      if (strtod(buf, NULL) != v.n)
        snprintf(buf, sizeof buf, "%.17g", v.n);
    }
    return str(c, buf);
  }
  case BOOL:
    return str(c, v.n ? "true" : "false");
  case NIL:
    return str(c, "null");
  case UNDEF:
    return str(c, "undefined");
  case OBJ: {
    V fn = get(c, v, "toString");
    if (fn.tag == OBJ) {
      V t = call(c, fn, v, 0, NULL);
      if (t.tag == OBJ)
        return JS_ThrowTypeError(c, "cannot convert object to primitive");
      return tostring(c, t);
    }
    return str(c, "[object Object]");
  }
  default:
    return JS_EXCEPTION;
  }
}
V primitive(Ctx *c, V v) {
  if (v.tag != OBJ)
    return v;
  V fn = get(c, v, "valueOf");
  if (fn.tag == OBJ && (fn.o->native || fn.o->code)) {
    V t = call(c, fn, v, 0, NULL);
    if (t.tag != OBJ)
      return t;
  }
  return tostring(c, v);
}
// Property tables and native APIs use NUL-terminated keys. Reserve the
// modified UTF-8 encoding of U+0000 so a JS key can contain that code unit.
V property_key(Ctx *c, V v) {
  V key = tostring(c, v);
  if (key.tag != STR || !memchr(key.o->str, 0, key.o->len))
    return key;
  size_t n = key.o->len;
  for (size_t i = 0; i < key.o->len; i++)
    if (!key.o->str[i])
      n++;
  V encoded = string(c, NULL, n);
  if (encoded.tag != STR)
    return JS_EXCEPTION;
  char *out = encoded.o->str;
  for (size_t i = 0; i < key.o->len; i++) {
    if (key.o->str[i])
      *out++ = key.o->str[i];
    else {
      *out++ = (char)0xc0;
      *out++ = (char)0x80;
    }
  }
  return encoded;
}
V key_text(Ctx *c, const char *key) {
  V v = str(c, key);
  if (v.tag != STR)
    return JS_EXCEPTION;
  char *out = v.o->str;
  while (*key) {
    if ((unsigned char)key[0] == 0xc0 && (unsigned char)key[1] == 0x80) {
      *out++ = 0;
      key += 2;
    } else
      *out++ = *key++;
  }
  v.o->len = (size_t)(out - v.o->str);
  *out = 0;
  return v;
}
double tonumber(Ctx *c, V v) {
  if (v.tag == OBJ)
    v = primitive(c, v);
  if (v.tag == NUM || v.tag == BOOL)
    return v.n;
  if (v.tag == NIL)
    return 0;

  if (v.tag != STR)
    return NAN;
  if (memchr(v.o->str, 0, v.o->len))
    return NAN;
  char *s = v.o->str, *end;
  while (isspace((unsigned char)*s))
    s++;
  if (!*s)
    return 0;
  double n = strtod(s, &end);
  while (isspace((unsigned char)*end))
    end++;
  return *end ? NAN : n;
}
int JS_ToBool(Ctx *c, V v) {
  (void)c;
  return truth(v);
}
int JS_ToFloat64(Ctx *c, double *out, V v) {
  *out = tonumber(c, v);
  return c->failed ? -1 : 0;
}
int JS_ToInt64(Ctx *c, int64_t *out, V v) {
  double n = tonumber(c, v);
  if (!isfinite(n) || n < -0x1p63 || n >= 0x1p63)
    return -1;
  *out = (int64_t)n;
  return 0;
}
const char *JS_ToCStringLen(Ctx *c, size_t *len, V v) {
  V x = tostring(c, v);
  if (x.tag != STR)
    return NULL;
  char *s = mem(c, NULL, x.o->len + 1);
  if (!s)
    return NULL;
  memcpy(s, x.o->str, x.o->len + 1);
  if (len)
    *len = x.o->len;
  return s;
}
const char *JS_ToCString(Ctx *c, V v) { return JS_ToCStringLen(c, NULL, v); }
void JS_FreeCString(Ctx *c, const char *p) { mem(c, (void *)p, 0); }
