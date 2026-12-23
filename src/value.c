#include "code.h"
#include <limits.h>
#include <math.h>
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
  if (s.o->units)
    return (size_t)s.o->units - 1;
  Units u = units(s);
  size_t len = 0;
  while (next_unit(&u) >= 0)
    len++;
  if (len < INT_MAX)
    s.o->units = (int)len + 1;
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
      append_char(p, 0, start.low);
    memcpy(p + prefix, start.p, len);
    if (u->low)
      append_char(p + prefix + len, 0, last);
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
V native(Ctx *c, Native fn, const char *name, int arity) {
  V v = object(c, c->function_proto);
  if (v.tag == OBJ) {
    v.o->native = fn;
    v.o->arity = arity;
    Key key = make_key(c, name ? name : "");
    v.o->self = key.bits ? key_string(c, key) : JS_UNDEFINED;
  }
  return c->failed ? JS_EXCEPTION : v;
}
static int slot(Obj *o, Key key) {
  unsigned mask = (unsigned)o->cap * 2 - 1;
  unsigned i = (unsigned)(key.bits * 0x9e3779b97f4a7c15u >> 32) & mask;
  while (o->slots[i] && o->props[o->slots[i] - 1].key.bits != key.bits)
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
Prop *own_key(V v, Key key) {
  if (v.tag != OBJ)
    return NULL;
  Obj *o = v.o;
  if (o->slots) {
    int i = o->slots[slot(o, key)];
    return i ? o->props + i - 1 : NULL;
  }
  for (int i = 0; i < o->count; i++)
    if (o->props[i].key.bits == key.bits)
      return o->props + i;
  return NULL;
}
Prop *own(Ctx *c, V v, const char *name) {
  return own_key(v, find_key(c, name));
}
Prop *define_key(Ctx *c, V v, Key key) {
  if (c->failed || v.tag != OBJ)
    return NULL;
  Prop *p = own_key(v, key);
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
  p = o->props + o->count++;
  *p = (Prop){.key = key};
  if (o->slots)
    o->slots[slot(o, key)] = o->count;
  if (o->array && is_index(key) && key_index(key) >= o->len)
    o->len = (size_t)key_index(key) + 1;
  return p;
}
Prop *define(Ctx *c, V v, const char *name) {
  Key key = make_key(c, name);
  return key.bits ? define_key(c, v, key) : NULL;
}
V prototype(Ctx *c, V v) {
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
V unbox(V v) { return v.tag == OBJ && v.o->kind == BOX_OBJECT ? v.o->self : v; }
// What a function is called and the characters and length of things are not
// stored as properties.
static bool built_in(Ctx *c, V v, Key key) {
  if (!is_index(key) && key.bits != c->length.bits && key.bits != c->name.bits)
    return false;
  if (callable(v))
    return !is_index(key) && v.o->kind != CHANGED_FUNCTION;
  if (key.bits == c->name.bits)
    return false;
  V text = unbox(v);
  return text.tag == STR ? !is_index(key) || key_index(key) < unit_length(text)
                         : v.tag == OBJ && v.o->array && !is_index(key);
}
static V built_in_value(Ctx *c, V v, Key key) {
  if (callable(v)) {
    Code *code = v.o->code;
    if (key.bits == c->length.bits)
      return num(code ? code->arity : v.o->arity);
    return !code        ? v.o->self
           : code->name ? key_string(c, name_key(code->name))
                        : str(c, "");
  }
  V text = unbox(v);
  if (!is_index(key))
    return num((double)(text.tag == STR ? unit_length(text) : v.o->len));
  Units u = units(text);
  for (uint32_t i = key_index(key); i; i--)
    next_unit(&u);
  return take_units(c, &u, 1);
}
// The first object from v upwards that has the key, or undefined. Its property
// goes to p, or NULL if the key is built in.
static V owner(Ctx *c, V v, Key key, Prop **p) {
  bool common = !is_index(key) && key.bits != c->length.bits &&
                key.bits != c->name.bits; // built in nowhere
  for (int n = 0; n < 512 && v.tag != NIL; n++) {
    *p = own_key(v, key);
    if (*p || (!common && built_in(c, v, key)))
      return v;
    v = v.tag == OBJ ? v.o->proto : prototype(c, v);
  }
  *p = NULL;
  return JS_UNDEFINED;
}
Prop *lookup(Ctx *c, V v, Key key) {
  Prop *p;
  owner(c, v, key, &p);
  return p;
}
bool has_own_key(Ctx *c, V v, Key key) {
  return own_key(v, key) || built_in(c, v, key);
}
bool has_key(Ctx *c, V v, Key key) {
  Prop *p;
  return owner(c, v, key, &p).tag != UNDEF;
}
static V unreadable(Ctx *c, V v, const char *name) {
  return JS_ThrowTypeError(c, "cannot read '%s' from %s", name,
                           v.tag == NIL ? "null" : "undefined");
}
static inline V read(Ctx *c, V v, Key key, V self) {
  if (c->failed)
    return JS_EXCEPTION;
  if (v.tag == UNDEF || v.tag == NIL)
    return unreadable(c, v, key_chars(key, (char[KEY_CHARS]){0}));
  if (v.tag == OBJ && v.o->array && key.bits == c->length.bits)
    return num(v.o->len);
  Prop *p;
  V from = owner(c, v, key, &p);
  if (!p)
    return from.tag == UNDEF ? JS_UNDEFINED : built_in_value(c, from, key);
  return p->get.tag == OBJ ? call(c, p->get, self, 0, NULL) : p->value;
}
V get_key(Ctx *c, V v, Key key) { return read(c, v, key, v); }
V get_above(Ctx *c, V from, Key key, V self) {
  return read(c, from, key, self);
}
void change_function(Ctx *c, V v) {
  Key keys[] = {c->length, c->name};
  for (int i = 0; i < 2; i++) {
    V value = built_in_value(c, v, keys[i]);
    Prop *p = define_key(c, v, keys[i]);
    if (p) {
      p->value = value;
      p->hidden = p->readonly = true;
    }
  }
  if (!c->failed)
    v.o->kind = CHANGED_FUNCTION;
}
V get(Ctx *c, V v, const char *name) {
  Key key = find_key(c, name);
  if (key.bits)
    return get_key(c, v, key);
  // No object can have a name that is not in use.
  if (c->failed)
    return JS_EXCEPTION;
  return v.tag == UNDEF || v.tag == NIL ? unreadable(c, v, name) : JS_UNDEFINED;
}
static int by_index(const void *a, const void *b) {
  uint32_t x = key_index(*(const Key *)a), y = key_index(*(const Key *)b);
  return (x > y) - (x < y);
}
// Indices ascending, then names in the order they were added.
Key *own_keys(Ctx *c, V v, size_t *count) {
  *count = 0;
  V text = unbox(v);
  size_t n = 0, chars = text.tag == STR ? unit_length(text) : 0;
  if (v.tag != OBJ && !chars)
    return NULL;
  Obj *o = v.o;
  size_t size = chars + (size_t)o->count;
  Key *keys = size ? mem(c, NULL, size * sizeof *keys) : NULL;
  if (!keys)
    return NULL;
  for (; n < chars; n++)
    keys[n] = index_key(c, n);
  bool sorted = true;
  for (int i = 0; i < o->count; i++) {
    Key key = o->props[i].key;
    if (o->props[i].hidden || !is_index(key))
      continue;
    sorted = sorted && (!n || key_index(keys[n - 1]) < key_index(key));
    keys[n++] = key;
  }
  if (!sorted)
    qsort(keys, n, sizeof *keys, by_index);
  for (int i = 0; i < o->count; i++)
    if (!o->props[i].hidden && !is_index(o->props[i].key))
      keys[n++] = o->props[i].key;
  *count = n;
  return keys;
}
void add_element(Ctx *c, V array, size_t i, V x) {
  Prop *p = c->failed ? NULL : define_key(c, array, index_key(c, i));
  if (p)
    p->value = x;
}
// Add the names that owner has and nothing before it on the way from v does.
static void add_names(Ctx *c, V out, V v, V owner) {
  size_t count;
  Key *keys = own_keys(c, owner, &count);
  for (size_t i = 0; i < count && !c->failed; i++) {
    V o = v;
    while (o.o != owner.o && !has_own_key(c, o, keys[i]))
      o = prototype(c, o);
    if (o.o == owner.o)
      add_element(c, out, out.o->len, key_string(c, keys[i]));
  }
  mem(c, keys, 0);
}
V own_names(Ctx *c, V v) {
  V out = array(c);
  if (!c->failed)
    add_names(c, out, v, v);
  return out;
}
V items(Ctx *c, V v) {
  V text = unbox(v);
  if (v.tag == OBJ && (v.o->array || v.o->kind == ARGUMENTS_OBJECT))
    return v;
  if (text.tag != STR)
    return JS_ThrowTypeError(c, "value is not iterable");
  V out = array(c);
  for (size_t i = 0, next; i < text.o->len && !c->failed; i = next) {
    next = i + 1; // past the bytes that continue a character
    while (next < text.o->len &&
           ((unsigned char)text.o->str[next] & 0xc0) == 0x80)
      next++;
    add_element(c, out, out.o->len, string(c, text.o->str + i, next - i));
  }
  return c->failed ? JS_EXCEPTION : out;
}
void add_items(Ctx *c, V array, V items, size_t start) {
  for (size_t i = start; !c->failed && tick(c); i++) {
    V len = get_key(c, items, c->length);
    if (len.tag != NUM || !((double)i < len.n))
      break;
    add_element(c, array, array.o->len, get_key(c, items, index_key(c, i)));
  }
}
V all_names(Ctx *c, V v) {
  V out = array(c);
  for (V o = v; o.tag > NIL && !c->failed; o = prototype(c, o))
    add_names(c, out, v, o);
  if (!c->failed)
    out.o->self = v;
  return out;
}
int refuse(Ctx *c, const char *fmt, Key key) {
  if (c->compat)
    return 0;
  JS_ThrowTypeError(c, fmt, key_chars(key, (char[KEY_CHARS]){0}));
  return -1;
}
int del(Ctx *c, V v, Key key) {
  if (v.tag == UNDEF || v.tag == NIL) {
    unreadable(c, v, key_chars(key, (char[KEY_CHARS]){0}));
    return -1;
  }
  if (callable(v) && built_in(c, v, key))
    change_function(c, v);
  Prop *p = own_key(v, key);
  if (p ? p->fixed : built_in(c, v, key))
    return refuse(c, "cannot delete '%s'", key);
  if (!p)
    return 1;
  Obj *o = v.o;
  if (o->slots && (equal(v, c->global) || equal(v, c->unset))) {
    // Close the probe cluster before moving the last entry into the hole.
    unsigned i = (unsigned)slot(o, key), mask = (unsigned)o->cap * 2 - 1;
    o->slots[i] = 0;
    for (i = (i + 1) & mask; o->slots[i]; i = (i + 1) & mask) {
      int entry = o->slots[i];
      o->slots[i] = 0;
      o->slots[slot(o, o->props[entry - 1].key)] = entry;
    }
    if (p != &o->props[--o->count]) {
      *p = o->props[o->count];
      o->slots[slot(o, p->key)] = (int)(p - o->props) + 1;
    }
  } else {
    o->count--;
    memmove(p, p + 1, (size_t)(o->props + o->count - p) * sizeof *p);
    index_props(o);
  }
  return 1;
}
double array_length(Ctx *c, V x) {
  double n = tonumber(c, x);
  if (!isfinite(n) || n < 0 || n > UINT32_MAX || floor(n) != n)
    fail(c, "RangeError", "invalid array length");
  return c->failed ? -1 : n;
}
static int set_length(Ctx *c, V v, V x) {
  Obj *o = v.o;
  double n = array_length(c, x);
  if (c->failed)
    return -1;
  if (o->fixed_length && n != o->len)
    return refuse(c, "cannot assign to read-only '%s'", c->length);
  size_t len = (size_t)n;
  if (len < o->len) {
    // An element that cannot be deleted stops the array from shrinking.
    for (int i = 0; i < o->count; i++) {
      Prop *p = o->props + i;
      if (p->fixed && is_index(p->key) && key_index(p->key) >= len)
        len = (size_t)key_index(p->key) + 1;
    }
    int j = 0;
    for (int i = 0; i < o->count; i++) {
      Key k = o->props[i].key;
      if (!is_index(k) || key_index(k) < len)
        o->props[j++] = o->props[i];
    }
    o->count = j;
    index_props(o);
  }
  o->len = len;
  return len == n ? 1 : refuse(c, "cannot shorten '%s'", c->length);
}
static int use_setter(Ctx *c, Prop *p, V self, Key key, V x) {
  if (p->set.tag != OBJ)
    return refuse(c, "cannot set '%s', which has no setter", key);
  call(c, p->set, self, 1, &x);
  return c->failed ? -1 : 1;
}
int put_key(Ctx *c, V v, Key key, V x) {
  char chars[KEY_CHARS];
  if (c->failed || x.tag == EXC)
    return -1;
  if (v.tag == UNDEF || v.tag == NIL)
    JS_ThrowTypeError(c, "cannot set '%s' on %s", key_chars(key, chars),
                      v.tag == NIL ? "null" : "undefined");
  if (v.tag != OBJ)
    return c->failed ? -1 : refuse(c, "cannot set '%s' on primitive", key);
  Obj *o = v.o;
  // An inherited property has a say too, unless it is a plain one.
  Prop *p = own_key(v, key), *rule = p;
  V from = p || built_in(c, v, key) ? v : owner(c, o->proto, key, &rule);
  if (rule && rule->accessor)
    return use_setter(c, rule, v, key, x);
  if (rule && rule->constant) {
    JS_ThrowTypeError(c, "assignment to constant '%s'", key_chars(key, chars));
    return -1;
  }
  if (rule && rule->readonly)
    return refuse(c, "cannot assign to read-only '%s'", key);
  if (!p) {
    if (from.tag != UNDEF && !rule) {
      if (equal(from, v) && o->array)
        return set_length(c, v, x);
      if (!from.o->array || from.o->fixed_length)
        return refuse(c, "cannot assign to read-only '%s'", key);
    }
    if (o->fixed_length && is_index(key) && key_index(key) >= o->len)
      return refuse(c, "cannot add '%s'", key);
    p = define_key(c, v, key);
  }
  if (!p)
    return -1;
  p->value = x;
  return 1;
}
int put_above(Ctx *c, V from, Key key, V self, V x) {
  if (!c->failed && from.tag == NIL) {
    JS_ThrowTypeError(c, "cannot set '%s' above a prototype without one",
                      key_chars(key, (char[KEY_CHARS]){0}));
    return -1;
  }
  Prop *rule = c->failed ? NULL : lookup(c, from, key);
  if (rule && rule->accessor)
    return use_setter(c, rule, self, key, x);
  Prop *p = own_key(self, key);
  if ((rule && rule->readonly) || (p && p->accessor))
    return refuse(c, "cannot assign to read-only '%s'", key);
  if (self.tag != OBJ || has_own_key(c, self, key))
    return put_key(c, self, key, x);
  // Nothing that self inherits has a say, unlike in put_key.
  if ((p = define_key(c, self, key)))
    p->value = x;
  return p ? 1 : -1;
}
int put(Ctx *c, V v, const char *name, V x) {
  Key key = make_key(c, name);
  return key.bits ? put_key(c, v, key, x) : -1;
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
// Ask an object for a primitive, trying the method that suits the use first.
static V convert(Ctx *c, V v, bool text) {
  for (int i = 0; i < 2; i++) {
    V fn = get(c, v, text != i ? "toString" : "valueOf");
    V result = callable(fn) ? call(c, fn, v, 0, NULL) : v;
    if (result.tag != OBJ)
      return result;
  }
  return JS_ThrowTypeError(c, "cannot convert object to primitive");
}
V tostring(Ctx *c, V v) {
  if (c->failed)
    return JS_EXCEPTION;
  switch (v.tag) {
  case STR:
    return v;
  case NUM:
    return number_string(c, v.n, 10);
  case BOOL:
    return str(c, v.n ? "true" : "false");
  case NIL:
    return str(c, "null");
  case UNDEF:
    return str(c, "undefined");
  case OBJ:
    return tostring(c, convert(c, v, true));
  default:
    return JS_EXCEPTION;
  }
}
V primitive(Ctx *c, V v) { return v.tag == OBJ ? convert(c, v, false) : v; }
double tonumber(Ctx *c, V v) {
  if (v.tag == OBJ)
    v = primitive(c, v);
  if (v.tag == NUM || v.tag == BOOL)
    return v.n;
  if (v.tag == NIL)
    return 0;
  return v.tag == STR ? string_number(v) : NAN;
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
