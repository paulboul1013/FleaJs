#define _POSIX_C_SOURCE 200809L
#include "code.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FN(name) static V name(Ctx *c, V self, int n, V *a)
#define ARG(i) ((i) < n ? a[i] : JS_UNDEFINED)
#define UNUSED()                                                               \
  (void)c;                                                                     \
  (void)self;                                                                  \
  (void)n;                                                                     \
  (void)a

void install(Ctx *c, V obj, const char *key, V value) {
  if (c->failed)
    return;
  Prop *p = define(c, obj, key);
  if (p) {
    p->hidden = true;
    p->value = value;
  }
}
// For what no script may change.
static void install_fixed(Ctx *c, V obj, const char *key, V value) {
  install(c, obj, key, value);
  Prop *p = own(c, obj, key);
  if (p)
    p->readonly = p->fixed = true;
}
static V constructor(Ctx *c, const char *name, Native f, V proto) {
  V fn = native(c, f, name, 1);
  install(c, c->global, name, fn);
  install_fixed(c, fn, "prototype", proto);
  install(c, proto, "constructor", fn);
  return fn;
}
static int length(Ctx *c, V v) {
  double x = tonumber(c, get(c, v, "length"));
  if (x > INT_MAX) {
    JS_ThrowTypeError(c, "length too large");
    return 0;
  }
  return x > 0 ? (int)x : 0;
}
static int relative(double x, int len) {
  if (isnan(x))
    return 0;
  x = trunc(x);
  if (x < 0)
    x += len;
  return x < 0 ? 0 : x > len ? len : (int)x;
}

typedef struct {
  char *data;
  size_t len, cap;
} Buffer;
static void append(Ctx *c, Buffer *b, V s) {
  if (s.tag != STR || c->failed)
    return;
  if (s.o->len > SIZE_MAX / 2 - b->len) {
    JS_ThrowOutOfMemory(c);
    return;
  }
  size_t size = b->len + s.o->len + 1;
  if (size > b->cap) {
    char *p = mem(c, b->data, size * 2);
    if (!p)
      return;
    b->data = p;
    b->cap = size * 2;
  }
  b->len = append_text(b->data, b->len, s.o->str, s.o->len);
}
static V finish(Ctx *c, Buffer *b) {
  V result =
      c->failed ? JS_EXCEPTION : string(c, b->data ? b->data : "", b->len);
  if (b->data)
    mem(c, b->data, 0);
  return result;
}
static V box_new(Ctx *c, V v) {
  V box = object(c, prototype(c, v));
  if (box.tag == OBJ) {
    box.o->kind = BOX_OBJECT;
    box.o->self = v;
  }
  return box;
}
V object_new(Ctx *c, V self, int n, V *a) {
  UNUSED();
  V v = ARG(0);
  return v.tag == UNDEF || v.tag == NIL ? object(c, c->object_proto)
         : v.tag == OBJ                 ? v
                                        : box_new(c, v);
}
// One entry of a property descriptor, which may leave it out.
typedef struct {
  bool given;
  V value;
} Entry;
static Entry entry(Ctx *c, V descriptor, const char *name) {
  Key key = find_key(c, name);
  bool given = key.bits && !c->failed && has_key(c, descriptor, key);
  return (Entry){given, given ? get_key(c, descriptor, key) : JS_UNDEFINED};
}
static bool same_value(V a, V b) {
  if (a.tag == NUM && b.tag == NUM && (isnan(a.n) || a.n == 0))
    return isnan(a.n) ? isnan(b.n) : b.n == 0 && !signbit(a.n) == !signbit(b.n);
  return equal(a, b);
}
static V redefined(Ctx *c, Key key) {
  return JS_ThrowTypeError(c, "cannot redefine '%s'",
                           key_chars(key, (char[KEY_CHARS]){0}));
}
static V define_from(Ctx *c, V o, Key key, V d) {
  if (d.tag != OBJ)
    return JS_ThrowTypeError(c, "invalid property descriptor");
  Entry listed = entry(c, d, "enumerable"), loose = entry(c, d, "configurable"),
        value = entry(c, d, "value"), writable = entry(c, d, "writable"),
        get = entry(c, d, "get"), set = entry(c, d, "set");
  if (c->failed || !key.bits)
    return JS_EXCEPTION;
  bool accessor = get.given || set.given, data = value.given || writable.given;
  if ((get.value.tag != UNDEF && !callable(get.value)) ||
      (set.value.tag != UNDEF && !callable(set.value)) || (accessor && data))
    return JS_ThrowTypeError(c, "invalid accessor");
  bool visible = truth(listed.value), open = truth(loose.value),
       write = truth(writable.value);
  if (callable(o) && has_own_key(c, o, key) && !own_key(o, key))
    change_function(c, o);
  Prop *p = own_key(o, key), built_in;
  bool length = !p && o.o->array && key.bits == c->length.bits;
  if (!p && has_own_key(c, o, key)) {
    built_in = (Prop){.value = get_key(c, o, key),
                      .hidden = !is_index(key),
                      .readonly = !length || o.o->fixed_length,
                      .fixed = true};
    p = &built_in;
    if (length && value.given)
      value.value = num(array_length(c, value.value));
    if (c->failed)
      return JS_EXCEPTION;
  }
  if (!p) {
    if (o.o->fixed_length && is_index(key) && key_index(key) >= o.o->len)
      return redefined(c, key);
    p = define_key(c, o, key);
    if (!p)
      return JS_EXCEPTION;
    p->hidden = p->readonly = p->fixed = true;
  } else if (p->fixed || p->constant) {
    bool same = !open && !(listed.given && visible == p->hidden) &&
                (!accessor || p->accessor) && (!data || !p->accessor) &&
                (!get.given || same_value(get.value, p->get)) &&
                (!set.given || same_value(set.value, p->set));
    if (same && data && (p->readonly || p->constant))
      same = !write && (!value.given || same_value(value.value, p->value));
    if (!same)
      return redefined(c, key);
  }
  if (length) {
    if (value.given)
      put_key(c, o, key, value.value);
    o.o->fixed_length |= writable.given && !write;
    if (value.given && !c->failed && o.o->len != value.value.n)
      return redefined(c, key); // an element could not be deleted
    return c->failed ? JS_EXCEPTION : o;
  }
  if (accessor || (data && p->accessor)) {
    if (p->accessor != accessor) {
      p->value = p->get = p->set = JS_UNDEFINED;
      p->readonly = !accessor;
    }
    p->accessor = accessor;
  }
  if (get.given)
    p->get = get.value;
  if (set.given)
    p->set = set.value;
  if (value.given)
    p->value = value.value;
  if (writable.given)
    p->readonly = !write;
  if (listed.given)
    p->hidden = !visible;
  if (loose.given)
    p->fixed = !open;
  return o;
}
FN(define_property) {
  UNUSED();
  if (ARG(0).tag != OBJ)
    return JS_ThrowTypeError(c, "expected object");
  return define_from(c, a[0], value_key(c, ARG(1)), ARG(2));
}
FN(create) {
  UNUSED();
  V p = ARG(0), all = ARG(1);
  if ((p.tag != NIL && p.tag != OBJ) || all.tag == NIL)
    return JS_ThrowTypeError(c, "invalid prototype");
  V out = object(c, p);
  size_t count = 0;
  Key *keys = all.tag == UNDEF ? NULL : own_keys(c, all, &count);
  for (size_t i = 0; i < count && !c->failed; i++)
    define_from(c, out, keys[i], get_key(c, all, keys[i]));
  mem(c, keys, 0);
  return c->failed ? JS_EXCEPTION : out;
}
FN(proto_get) {
  UNUSED();
  return prototype(c, self);
}
FN(proto_set) {
  UNUSED();
  V p = ARG(0);
  if (self.tag != OBJ || (p.tag != OBJ && p.tag != NIL))
    return JS_UNDEFINED;
  for (V o = p; o.tag == OBJ; o = o.o->proto)
    if (o.o == self.o)
      return JS_ThrowTypeError(c, "cyclic prototype");
  self.o->proto = p;
  return JS_UNDEFINED;
}
FN(obj_string) {
  UNUSED();
  static const char *const kinds[] = {
      [PLAIN_OBJECT] = "Object", [ARGUMENTS_OBJECT] = "Arguments",
      [ERROR_OBJECT] = "Error",  [REGEX_OBJECT] = "RegExp",
      [MATH_OBJECT] = "Math",    [JSON_OBJECT] = "JSON"};
  V v = unbox(self);
  const char *kind = v.tag == UNDEF  ? "Undefined"
                     : v.tag == NIL  ? "Null"
                     : v.tag == BOOL ? "Boolean"
                     : v.tag == NUM  ? "Number"
                     : v.tag == STR  ? "String"
                     : callable(v)   ? "Function"
                     : v.o->array    ? "Array"
                                     : kinds[v.o->kind];
  char text[32];
  snprintf(text, sizeof text, "[object %s]", kind);
  return str(c, text);
}
FN(has_own) {
  UNUSED();
  Key k = value_key(c, ARG(0));
  return boolean(k.bits && has_own_key(c, self, k));
}
FN(keys) {
  UNUSED();
  if (ARG(0).tag <= NIL)
    return JS_ThrowTypeError(c, "expected object");
  return own_names(c, a[0]);
}
FN(fn_new) {
  UNUSED();
  return JS_ThrowTypeError(c, "dynamic functions unsupported");
}
FN(nothing) {
  UNUSED();
  return JS_UNDEFINED;
}
FN(fn_string) {
  UNUSED();
  if (!callable(self))
    return JS_ThrowTypeError(c, "expected function");
  Code *code = self.o->code;
  if (code)
    return string(c, code->source, (size_t)code->length);
  Buffer b = {0};
  append(c, &b, str(c, "function "));
  append(c, &b, self.o->self);
  append(c, &b, str(c, "() { [native code] }"));
  return finish(c, &b);
}
FN(fn_call) { return call(c, self, ARG(0), n ? n - 1 : 0, n ? a + 1 : NULL); }
V apply(Ctx *c, Caller *how, V fn, V self, V args) {
  int len = length(c, args);
  if ((size_t)len > SIZE_MAX / sizeof(V))
    return JS_ThrowOutOfMemory(c);
  V *values = len ? mem(c, NULL, sizeof(V) * (size_t)len) : NULL;
  if (len && !values)
    return JS_EXCEPTION;
  for (int i = 0; i < len && !c->failed && tick(c); i++)
    values[i] = get_key(c, args, index_key(c, i));
  V result = c->failed ? JS_EXCEPTION : how(c, fn, self, len, values);
  if (values)
    mem(c, values, 0);
  return result;
}
FN(fn_apply) {
  V args = ARG(1);
  if (args.tag == UNDEF || args.tag == NIL)
    return call(c, self, ARG(0), 0, NULL);
  if (args.tag != OBJ)
    return JS_ThrowTypeError(c, "expected array-like arguments");
  return apply(c, call, self, ARG(0), args);
}

FN(arr_new) {
  UNUSED();
  V out = array(c);
  if (n == 1 && a[0].tag == NUM)
    put(c, out, "length", a[0]);
  else
    for (int i = 0; i < n && !c->failed; i++)
      add_element(c, out, i, a[i]);
  return out;
}
FN(is_array) {
  UNUSED();
  return boolean(n && a[0].tag == OBJ && a[0].o->array);
}
// Methods that change their object throw in both modes when they cannot.
static void insist(Ctx *c, int changed) {
  if (!changed)
    JS_ThrowTypeError(c, "cannot change a read-only object");
}
FN(push) {
  int len = length(c, self);
  if (n > INT_MAX - len)
    return JS_ThrowTypeError(c, "array too long");
  for (int i = 0; i < n && !c->failed; i++)
    insist(c, put_key(c, self, index_key(c, len++), a[i]));
  if (!c->failed)
    insist(c, put_key(c, self, c->length, num(len)));
  return num(len);
}
FN(pop) {
  UNUSED();
  int len = length(c, self);
  if (!len) {
    if (!c->failed)
      insist(c, put_key(c, self, c->length, num(0)));
    return JS_UNDEFINED;
  }
  V result = get_key(c, self, index_key(c, len - 1));
  if (!c->failed)
    insist(c, del(c, self, index_key(c, len - 1)));
  if (!c->failed)
    insist(c, put_key(c, self, c->length, num(len - 1)));
  return result;
}
FN(arr_slice) {
  int len = length(c, self), start = relative(tonumber(c, ARG(0)), len);
  int end = ARG(1).tag == UNDEF ? len : relative(tonumber(c, a[1]), len);
  V out = array(c);
  for (int i = start; i < end && !c->failed && tick(c); i++)
    if (has_key(c, self, index_key(c, i)))
      add_element(c, out, i - start, get_key(c, self, index_key(c, i)));
  put(c, out, "length", num(end > start ? end - start : 0));
  return out;
}
FN(arr_index) {
  int len = length(c, self), start = relative(tonumber(c, ARG(1)), len);
  for (int i = start; i < len && !c->failed && tick(c); i++)
    if (has_key(c, self, index_key(c, i)) &&
        equal(get_key(c, self, index_key(c, i)), ARG(0)))
      return num(i);
  return num(-1);
}
enum Action { MAP, FILTER, EACH, REDUCE };
static V iterate(Ctx *c, V self, int n, V *a, enum Action action) {
  if (!callable(ARG(0)))
    return JS_ThrowTypeError(c, "callback required");
  int len = length(c, self), j = 0;
  V out = action == REDUCE ? ARG(1) : action == EACH ? JS_UNDEFINED : array(c);
  bool initialized = n > 1;
  for (int i = 0; i < len && !c->failed && tick(c); i++) {
    if (!has_key(c, self, index_key(c, i)))
      continue;
    V item = get_key(c, self, index_key(c, i));
    if (action == REDUCE && !initialized) {
      out = item;
      initialized = true;
      continue;
    }
    V args[] = {out, item, num(i), self};
    V v = action == REDUCE ? call(c, a[0], JS_UNDEFINED, 4, args)
                           : call(c, a[0], ARG(1), 3, args + 1);
    if (c->failed)
      return JS_EXCEPTION;
    if (action == REDUCE)
      out = v;
    if (action == MAP)
      add_element(c, out, i, v);
    if (action == FILTER && truth(v))
      add_element(c, out, j++, item);
  }
  if (action == MAP)
    put(c, out, "length", num(len));
  if (action == REDUCE && !initialized)
    return JS_ThrowTypeError(c, "empty reduction");
  return out;
}
FN(map) { return iterate(c, self, n, a, MAP); }
FN(filter) { return iterate(c, self, n, a, FILTER); }
FN(each) { return iterate(c, self, n, a, EACH); }
FN(reduce) { return iterate(c, self, n, a, REDUCE); }

FN(join) {
  Buffer b = {0};
  int len = length(c, self);
  V sep = ARG(0).tag == UNDEF ? str(c, ",") : tostring(c, a[0]);
  for (int i = 0; i < len && !c->failed && tick(c); i++) {
    if (i)
      append(c, &b, sep);
    V item = get_key(c, self, index_key(c, i));
    if (item.tag != NIL && item.tag != UNDEF && !equal(item, self))
      append(c, &b, tostring(c, item));
  }
  return finish(c, &b);
}
FN(arr_string) {
  V fn = get(c, self, "join");
  return callable(fn) ? call(c, fn, self, 0, NULL) : obj_string(c, self, n, a);
}

// Finish what new makes, for a subclass too. Without new there is only v.
static V box(V self, V proto, V v) {
  V above = self.tag == OBJ ? self.o->proto : JS_NULL;
  while (above.tag == OBJ && above.o != proto.o)
    above = above.o->proto;
  if (above.tag == OBJ) {
    self.o->self = v;
    self.o->kind = BOX_OBJECT;
    return self;
  }
  return v;
}
FN(str_new) {
  return box(self, c->string_proto, n ? tostring(c, a[0]) : str(c, ""));
}
FN(num_new) {
  return box(self, c->number_proto, num(n ? tonumber(c, a[0]) : 0));
}
FN(bool_new) { return box(self, c->bool_proto, boolean(truth(ARG(0)))); }
FN(value_of) {
  UNUSED();
  V v = unbox(self);
  return v.tag == OBJ ? JS_ThrowTypeError(c, "expected primitive") : v;
}
FN(primitive_string) { return tostring(c, value_of(c, self, n, a)); }
FN(num_string) {
  V x = value_of(c, self, n, a);
  if (x.tag != NUM)
    return JS_ThrowTypeError(c, "expected number");
  double radix = ARG(0).tag == UNDEF ? 10 : trunc(tonumber(c, a[0]));
  if (!c->failed && !(radix >= 2 && radix <= 36))
    return fail(c, "RangeError", "radix must be between 2 and 36");
  return c->failed ? JS_EXCEPTION : number_string(c, x.n, (int)radix);
}

FN(str_slice) {
  V s = tostring(c, self);
  if (s.tag != STR)
    return JS_EXCEPTION;
  int len = (int)unit_length(s), start = relative(tonumber(c, ARG(0)), len);
  int end = ARG(1).tag == UNDEF ? len : relative(tonumber(c, a[1]), len);
  Units u = units(s);
  for (int i = 0; i < start; i++)
    next_unit(&u);
  return take_units(c, &u, end > start ? (size_t)(end - start) : 0);
}
static bool starts_with(Units text, Units needle) {
  int unit;
  while ((unit = next_unit(&needle)) >= 0)
    if (next_unit(&text) != unit)
      return false;
  return true;
}

static V search(Ctx *c, V self, int n, V *a, bool reverse) {
  V s = tostring(c, self), part = tostring(c, ARG(0));
  if (s.tag != STR || part.tag != STR)
    return JS_EXCEPTION;
  double x = tonumber(c, ARG(1));
  int len = (int)unit_length(s);
  if (isnan(x))
    x = reverse ? len : 0;
  int start = x <= 0 ? 0 : x >= len ? len : (int)x;
  if (!part.o->len)
    return num(start);
  Units text = units(s), needle = units(part);
  int found = -1;
  for (int i = 0; i < len && (!reverse || i <= start) && tick(c); i++) {
    if ((reverse || i >= start) && starts_with(text, needle)) {
      found = i;
      if (!reverse)
        break;
    }
    next_unit(&text);
  }
  return num(found);
}
FN(str_index) { return search(c, self, n, a, false); }
FN(str_last) { return search(c, self, n, a, true); }
FN(includes) {
  V result = search(c, self, n, a, false);
  return boolean(result.tag == NUM && result.n >= 0);
}
FN(split) {
  V s = tostring(c, self), sep = ARG(0);
  uint32_t limit =
      ARG(1).tag == UNDEF ? UINT32_MAX : (uint32_t)integer(tonumber(c, a[1]));
  if (s.tag != STR || c->failed)
    return JS_EXCEPTION;
  if (sep.tag == OBJ && sep.o->kind == REGEX_OBJECT)
    return regex_split(c, s, sep, limit);
  V out = array(c);
  if (sep.tag != UNDEF)
    sep = tostring(c, sep);
  if (c->failed || !limit)
    return c->failed ? JS_EXCEPTION : out;
  if (sep.tag == UNDEF) {
    put(c, out, "0", s);
    return out;
  }
  size_t start = 0, len = s.o->len, width = sep.o->len;
  uint32_t count = 0;
  if (!width) {
    Units u = units(s);
    while ((u.p < u.end || u.low) && count < limit && !c->failed && tick(c))
      add_element(c, out, count++, take_units(c, &u, 1));
    return out;
  }
  for (size_t i = 0; i < len && !c->failed && tick(c);) {
    if (width <= len - i && !memcmp(s.o->str + i, sep.o->str, width)) {
      add_element(c, out, count++, string(c, s.o->str + start, i - start));
      if (count == limit)
        return out;
      i += width;
      start = i;
    } else
      i++;
  }
  add_element(c, out, count, string(c, s.o->str + start, len - start));
  return out;
}
FN(upper) {
  UNUSED();
  V s = tostring(c, self);
  return s.tag == STR ? change_case(c, s, true) : JS_EXCEPTION;
}
FN(lower) {
  UNUSED();
  V s = tostring(c, self);
  return s.tag == STR ? change_case(c, s, false) : JS_EXCEPTION;
}
FN(trim) {
  UNUSED();
  V s = tostring(c, self);
  if (s.tag != STR)
    return JS_EXCEPTION;
  const char *start = skip_space(s.o->str);
  return string(c, start,
                (size_t)(trim_space(start, s.o->str + s.o->len) - start));
}
V make_error(Ctx *c, const char *name, V message) {
  Prop *class = own(c, c->global, name);
  Prop *proto = class ? own(c, class->value, "prototype") : NULL;
  V result = object(c, proto ? proto->value : c->object_proto);
  if (message.tag != UNDEF)
    install(c, result, "message", tostring(c, message));
  if (result.tag == OBJ)
    result.o->kind = ERROR_OBJECT;
  return c->failed ? JS_EXCEPTION : result;
}
static V error_new(Ctx *c, const char *name, V message, V options) {
  V result = make_error(c, name, message);
  Key cause = find_key(c, "cause");
  if (options.tag == OBJ && cause.bits && has_key(c, options, cause))
    install(c, result, "cause", get_key(c, options, cause));
  return result;
}
#define ERROR_FN(name)                                                         \
  FN(name) {                                                                   \
    UNUSED();                                                                  \
    return error_new(c, #name, ARG(0), ARG(1));                                \
  }
ERROR_FN(Error)
ERROR_FN(TypeError)
ERROR_FN(RangeError)
ERROR_FN(InternalError)
ERROR_FN(SyntaxError)
ERROR_FN(ReferenceError)
FN(error_string) {
  UNUSED();
  V name = get(c, self, "name"), msg = get(c, self, "message");
  name = name.tag == UNDEF ? str(c, "Error") : tostring(c, name);
  msg = msg.tag == UNDEF ? str(c, "") : tostring(c, msg);
  if (name.tag != STR || msg.tag != STR)
    return JS_EXCEPTION;
  if (!msg.o->len)
    return name;
  if (!name.o->len)
    return msg;
  Buffer b = {0};
  append(c, &b, name);
  append(c, &b, str(c, ": "));
  append(c, &b, msg);
  return finish(c, &b);
}
FN(print) {
  UNUSED();
  for (int i = 0; i < n; i++) {
    V s = tostring(c, a[i]);
    if (s.tag != STR)
      return JS_EXCEPTION;
    if (i)
      putchar(' ');
    fwrite(s.o->str, 1, s.o->len, stdout);
  }
  putchar('\n');
  return JS_UNDEFINED;
}
#define UNARY(name, f)                                                         \
  FN(name) {                                                                   \
    UNUSED();                                                                  \
    return num(f(tonumber(c, ARG(0))));                                        \
  }
UNARY(absolute, fabs)
UNARY(floor_fn, floor)
UNARY(ceil_fn, ceil)
UNARY(root_fn, sqrt)
FN(round_fn) {
  UNUSED();
  double x = tonumber(c, ARG(0));
  double whole = floor(x);
  return num(copysign(x - whole >= 0.5 ? whole + 1 : whole, x));
}
FN(power_fn) {
  UNUSED();
  double x = tonumber(c, ARG(0));
  return num(power(x, tonumber(c, ARG(1))));
}
FN(minimum) {
  UNUSED();
  double x = INFINITY;
  for (int i = 0; i < n; i++) {
    double y = tonumber(c, a[i]);
    if (isnan(y))
      return num(y);
    if (y < x || (y == x && signbit(y)))
      x = y;
  }
  return num(x);
}
FN(maximum) {
  UNUSED();
  double x = -INFINITY;
  for (int i = 0; i < n; i++) {
    double y = tonumber(c, a[i]);
    if (isnan(y))
      return num(y);
    if (y > x || (y == x && !signbit(y)))
      x = y;
  }
  return num(x);
}
FN(is_nan) {
  UNUSED();
  return boolean(isnan(tonumber(c, ARG(0))));
}
FN(number_nan) {
  UNUSED();
  return boolean(n && a[0].tag == NUM && isnan(a[0].n));
}
FN(parse_integer) {
  UNUSED();
  V s = tostring(c, ARG(0));
  if (s.tag != STR)
    return JS_EXCEPTION;
  int radix = integer(tonumber(c, ARG(1)));
  bool valid = !radix || (radix >= 2 && radix <= 36);
  return num(valid ? integer_prefix(c, s, radix) : NAN);
}
#define METHOD(obj, key, fn, arity)                                            \
  install(c, obj, key, native(c, fn, key, arity))
static V error_class(Ctx *c, const char *name, Native fn, V parent) {
  V p = object(c, parent);
  V class = constructor(c, name, fn, p);
  if (!c->failed && parent.o != c->object_proto.o)
    class.o->proto = get(c, parent, "constructor");
  install(c, p, "name", str(c, name));
  return p;
}
FN(monotonic_now) {
  UNUSED();
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
    return JS_ThrowInternalError(c, "monotonic clock unavailable");
  return num((double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6);
}
void builtins(Ctx *c) {
  V g = c->global, o = c->object_proto, a = c->array_proto, s = c->string_proto,
    f = c->function_proto;
  install_fixed(c, g, "undefined", JS_UNDEFINED);
  install_fixed(c, g, "NaN", num(NAN));
  install_fixed(c, g, "Infinity", num(INFINITY));
  V obj = constructor(c, "Object", object_new, o);
  METHOD(obj, "create", create, 2);
  METHOD(obj, "keys", keys, 1);
  METHOD(obj, "defineProperty", define_property, 3);
  METHOD(o, "toString", obj_string, 0);
  METHOD(o, "hasOwnProperty", has_own, 1);
  Prop *proto = define(c, o, "__proto__");
  if (proto)
    *proto = (Prop){.key = proto->key,
                    .get = native(c, proto_get, "__proto__", 0),
                    .set = native(c, proto_set, "__proto__", 1),
                    .hidden = true,
                    .accessor = true};
  constructor(c, "Function", fn_new, f);
  f.o->native = nothing;
  f.o->self = str(c, "");
  METHOD(f, "toString", fn_string, 0);
  METHOD(f, "call", fn_call, 1);
  METHOD(f, "apply", fn_apply, 2);
  V arr = constructor(c, "Array", arr_new, a);
  METHOD(arr, "isArray", is_array, 1);
  METHOD(a, "push", push, 1);
  METHOD(a, "pop", pop, 0);
  METHOD(a, "join", join, 1);
  METHOD(a, "toString", arr_string, 0);
  METHOD(a, "map", map, 1);
  METHOD(a, "filter", filter, 1);
  METHOD(a, "forEach", each, 1);
  METHOD(a, "reduce", reduce, 1);
  METHOD(a, "slice", arr_slice, 2);
  METHOD(a, "indexOf", arr_index, 1);
  constructor(c, "String", str_new, s);
  constructor(c, "Boolean", bool_new, c->bool_proto);
  V number = constructor(c, "Number", num_new, c->number_proto);
  a.o->array = true;
  V primitives[] = {s, c->bool_proto, c->number_proto};
  V empty[] = {str(c, ""), boolean(false), num(0)};
  for (int i = 0; i < 3 && !c->failed; i++) {
    primitives[i].o->kind = BOX_OBJECT;
    primitives[i].o->self = empty[i];
    METHOD(primitives[i], "toString", i == 2 ? num_string : primitive_string,
           i == 2);
    METHOD(primitives[i], "valueOf", value_of, 0);
  }
  METHOD(number, "isNaN", number_nan, 1);
  METHOD(g, "isNaN", is_nan, 1);
  METHOD(g, "parseInt", parse_integer, 2);
  METHOD(s, "indexOf", str_index, 1);
  METHOD(s, "lastIndexOf", str_last, 1);
  METHOD(s, "includes", includes, 1);
  METHOD(s, "slice", str_slice, 2);
  METHOD(s, "split", split, 2);
  METHOD(s, "trim", trim, 0);
  METHOD(s, "toUpperCase", upper, 0);
  METHOD(s, "toLowerCase", lower, 0);
  V e = error_class(c, "Error", Error, o);
  install(c, e, "message", str(c, ""));
  METHOD(e, "toString", error_string, 0);
  error_class(c, "TypeError", TypeError, e);
  error_class(c, "SyntaxError", SyntaxError, e);
  error_class(c, "ReferenceError", ReferenceError, e);
  error_class(c, "RangeError", RangeError, e);
  error_class(c, "InternalError", InternalError, e);
  V math = object(c, o);
  install(c, g, "Math", math);
  if (math.tag == OBJ)
    math.o->kind = MATH_OBJECT;
  METHOD(math, "floor", floor_fn, 1);
  METHOD(math, "ceil", ceil_fn, 1);
  METHOD(math, "round", round_fn, 1);
  METHOD(math, "min", minimum, 2);
  METHOD(math, "max", maximum, 2);
  METHOD(math, "abs", absolute, 1);
  METHOD(math, "sqrt", root_fn, 1);
  METHOD(math, "pow", power_fn, 2);
  install_fixed(c, math, "PI", num(acos(-1)));
  V performance = object(c, o);
  install(c, g, "performance", performance);
  METHOD(performance, "now", monotonic_now, 0);
  V console = object(c, o);
  install(c, g, "console", console);
  METHOD(console, "log", print, 0);
  METHOD(console, "warn", print, 0);
  METHOD(console, "error", print, 0);
  METHOD(g, "print", print, 0);
}
