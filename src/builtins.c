#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <ctype.h>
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

static void install(Ctx *c, V obj, const char *key, V value) {
  if (c->failed)
    return;
  Prop *p = define(c, obj, key);
  if (p) {
    p->hidden = true;
    p->value = value;
  }
}
static V constructor(Ctx *c, const char *name, Native f, V proto) {
  V fn = native(c, f, name);
  install(c, c->global, name, fn);
  install(c, fn, "prototype", proto);
  install(c, proto, "constructor", fn);
  return fn;
}
static const char *index_key(char buf[32], int i) {
  snprintf(buf, 32, "%d", i);
  return buf;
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
static bool callable(V v) { return v.tag == OBJ && (v.o->native || v.o->code); }

FN(obj_new) {
  UNUSED();
  return ARG(0).tag == OBJ ? a[0] : object(c, c->object_proto);
}
FN(create) {
  UNUSED();
  V p = ARG(0);
  if (p.tag != NIL && p.tag != OBJ)
    return JS_ThrowTypeError(c, "invalid prototype");
  return object(c, p);
}
FN(obj_string) {
  UNUSED();
  return str(c, self.tag == OBJ && self.o->array ? "[object Array]"
                                                 : "[object Object]");
}
FN(has_own) {
  UNUSED();
  V k = property_key(c, ARG(0));
  return boolean(self.tag == OBJ && k.tag == STR && own(self, k.o->str));
}
FN(keys) {
  UNUSED();
  if (ARG(0).tag != OBJ)
    return JS_ThrowTypeError(c, "expected object");
  V out = array(c);
  char key[32];
  int j = 0;
  for (int i = 0; i < a[0].o->count && !c->failed; i++) {
    Prop *p = &a[0].o->props[i];
    if (!p->hidden && p->key)
      put(c, out, index_key(key, j++), key_text(c, p->key));
  }
  return out;
}
FN(define_property) {
  UNUSED();
  if (n < 3 || a[0].tag != OBJ || a[2].tag != OBJ)
    return JS_ThrowTypeError(c, "invalid property descriptor");
  V k = property_key(c, a[1]), d = a[2];
  V getter = get(c, d, "get"), setter = get(c, d, "set"),
    value = get(c, d, "value");
  bool hidden = !truth(get(c, d, "enumerable"));
  if (c->failed || k.tag != STR)
    return JS_EXCEPTION;
  if ((getter.tag != UNDEF && !callable(getter)) ||
      (setter.tag != UNDEF && !callable(setter)) ||
      ((own(d, "get") || own(d, "set")) && own(d, "value")))
    return JS_ThrowTypeError(c, "invalid accessor");
  Prop *p = define(c, a[0], k.o->str);
  if (!p)
    return JS_EXCEPTION;
  p->get = getter;
  p->set = setter;
  p->value = value;
  p->hidden = hidden;
  return a[0];
}
FN(fn_new) {
  UNUSED();
  return JS_ThrowTypeError(c, "dynamic functions unsupported");
}
FN(fn_call) { return call(c, self, ARG(0), n ? n - 1 : 0, n ? a + 1 : NULL); }
FN(fn_apply) {
  V args = ARG(1);
  if (args.tag == UNDEF || args.tag == NIL)
    return call(c, self, ARG(0), 0, NULL);
  if (args.tag != OBJ)
    return JS_ThrowTypeError(c, "expected array-like arguments");
  int len = length(c, args);
  char key[32];
  if ((size_t)len > SIZE_MAX / sizeof(V))
    return JS_ThrowOutOfMemory(c);
  V *values = len ? mem(c, NULL, sizeof(V) * (size_t)len) : NULL;
  if (len && !values)
    return JS_EXCEPTION;
  for (int i = 0; i < len && !c->failed && tick(c); i++)
    values[i] = get(c, args, index_key(key, i));
  V result = c->failed ? JS_EXCEPTION : call(c, self, ARG(0), len, values);
  if (values)
    mem(c, values, 0);
  return result;
}

FN(arr_new) {
  UNUSED();
  V out = array(c);
  char key[32];
  if (n == 1 && a[0].tag == NUM)
    put(c, out, "length", a[0]);
  else
    for (int i = 0; i < n && !c->failed; i++)
      put(c, out, index_key(key, i), a[i]);
  return out;
}
FN(is_array) {
  UNUSED();
  return boolean(n && a[0].tag == OBJ && a[0].o->array);
}
FN(push) {
  int len = length(c, self);
  char key[32];
  if (n > INT_MAX - len)
    return JS_ThrowTypeError(c, "array too long");
  for (int i = 0; i < n && !c->failed; i++)
    put(c, self, index_key(key, len++), a[i]);
  put(c, self, "length", num(len));
  return num(len);
}
FN(pop) {
  UNUSED();
  int len = length(c, self);
  char key[32];
  if (!len)
    return JS_UNDEFINED;
  V result = get(c, self, index_key(key, len - 1));
  put(c, self, "length", num(len - 1));
  return result;
}
FN(arr_slice) {
  int len = length(c, self), start = relative(tonumber(c, ARG(0)), len);
  int end = ARG(1).tag == UNDEF ? len : relative(tonumber(c, a[1]), len);
  V out = array(c);
  char key[32], dest[32];
  for (int i = start; i < end && !c->failed && tick(c); i++)
    put(c, out, index_key(dest, i - start), get(c, self, index_key(key, i)));
  return out;
}
FN(arr_index) {
  int len = length(c, self), start = relative(tonumber(c, ARG(1)), len);
  char key[32];
  for (int i = start; i < len && !c->failed && tick(c); i++)
    if (equal(get(c, self, index_key(key, i)), ARG(0)))
      return num(i);
  return num(-1);
}
enum Action { MAP, FILTER, EACH, REDUCE };
static V iterate(Ctx *c, V self, int n, V *a, enum Action action) {
  if (!callable(ARG(0)))
    return JS_ThrowTypeError(c, "callback required");
  int len = length(c, self), j = 0;
  char key[32];
  V out = action == REDUCE ? ARG(1) : action == EACH ? JS_UNDEFINED : array(c);
  bool initialized = n > 1;
  for (int i = 0; i < len && !c->failed && tick(c); i++) {
    if (self.tag == OBJ && !own(self, index_key(key, i)))
      continue;
    V item = get(c, self, index_key(key, i));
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
      put(c, out, index_key(key, i), v);
    if (action == FILTER && truth(v))
      put(c, out, index_key(key, j++), item);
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
  size_t size = b->len + s.o->len;
  if (size > b->cap) {
    char *p = mem(c, b->data, size * 2);
    if (!p)
      return;
    b->data = p;
    b->cap = size * 2;
  }
  if (s.o->len)
    memcpy(b->data + b->len, s.o->str, s.o->len);
  b->len = size;
}
static V finish(Ctx *c, Buffer *b) {
  V result =
      c->failed ? JS_EXCEPTION : string(c, b->data ? b->data : "", b->len);
  if (b->data)
    mem(c, b->data, 0);
  return result;
}
FN(join) {
  Buffer b = {0};
  int len = length(c, self);
  char key[32];
  V sep = ARG(0).tag == UNDEF ? str(c, ",") : tostring(c, a[0]);
  for (int i = 0; i < len && !c->failed && tick(c); i++) {
    if (i)
      append(c, &b, sep);
    V item = get(c, self, index_key(key, i));
    if (item.tag != NIL && item.tag != UNDEF && !equal(item, self))
      append(c, &b, tostring(c, item));
  }
  return finish(c, &b);
}

static V box(V self, V proto, V v) {
  if (self.tag == OBJ && equal(self.o->proto, proto)) {
    self.o->self = v;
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
  return self.tag == OBJ ? self.o->self : self;
}
FN(primitive_string) { return tostring(c, value_of(c, self, n, a)); }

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
  if (s.tag != STR)
    return JS_EXCEPTION;
  if (sep.tag == OBJ && own(sep, "source") && own(sep, "exec"))
    return regex_split(c, s, sep);
  V out = array(c);
  if (sep.tag == UNDEF) {
    put(c, out, "0", s);
    return out;
  }
  sep = tostring(c, sep);
  if (sep.tag != STR)
    return JS_EXCEPTION;
  size_t start = 0, len = s.o->len, width = sep.o->len;
  char key[32];
  int count = 0;
  if (!width) {
    Units u = units(s);
    while ((u.p < u.end || u.low) && !c->failed && tick(c))
      put(c, out, index_key(key, count++), take_units(c, &u, 1));
    return out;
  }
  for (size_t i = 0; i < len && !c->failed && tick(c);) {
    if (width <= len - i && !memcmp(s.o->str + i, sep.o->str, width)) {
      put(c, out, index_key(key, count++),
          string(c, s.o->str + start, i - start));
      i += width;
      start = i;
    } else
      i++;
  }
  put(c, out, index_key(key, count), string(c, s.o->str + start, len - start));
  return out;
}
static V change_case(Ctx *c, V self, int (*convert)(int)) {
  V s = tostring(c, self);
  if (s.tag != STR)
    return JS_EXCEPTION;
  V result = string(c, s.o->str, s.o->len);
  if (result.tag != STR)
    return JS_EXCEPTION;
  for (size_t i = 0; i < s.o->len; i++)
    result.o->str[i] = (char)convert((unsigned char)s.o->str[i]);
  return result;
}
FN(upper) {
  UNUSED();
  return change_case(c, self, toupper);
}
FN(lower) {
  UNUSED();
  return change_case(c, self, tolower);
}
FN(trim) {
  UNUSED();
  V s = tostring(c, self);
  if (s.tag != STR)
    return JS_EXCEPTION;
  size_t start = 0, end = s.o->len;
  while (start < end && isspace((unsigned char)s.o->str[start]))
    start++;
  while (end > start && isspace((unsigned char)s.o->str[end - 1]))
    end--;
  return string(c, s.o->str + start, end - start);
}
static V make_error(Ctx *c, const char *name, V message) {
  V result = object(c, get(c, get(c, c->global, name), "prototype"));
  if (message.tag != UNDEF)
    install(c, result, "message", tostring(c, message));
  return result;
}
#define ERROR_FN(name)                                                         \
  FN(name) {                                                                   \
    UNUSED();                                                                  \
    return make_error(c, #name, ARG(0));                                       \
  }
ERROR_FN(Error)
ERROR_FN(TypeError)
ERROR_FN(RangeError)
ERROR_FN(InternalError)
ERROR_FN(SyntaxError)
ERROR_FN(ReferenceError)
FN(error_string) {
  UNUSED();
  V name = tostring(c, get(c, self, "name")),
    msg = tostring(c, get(c, self, "message"));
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
  return num(x < 0 && x >= -0.5 ? -0. : floor(x + 0.5));
}
FN(power) {
  UNUSED();
  return num(pow(tonumber(c, ARG(0)), tonumber(c, ARG(1))));
}
FN(minimum) {
  UNUSED();
  double x = INFINITY;
  for (int i = 0; i < n; i++) {
    double y = tonumber(c, a[i]);
    if (isnan(y))
      return num(y);
    x = fmin(x, y);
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
    x = fmax(x, y);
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
  double r = tonumber(c, ARG(1));
  if (!isfinite(r))
    r = 0;
  if (r != 0 && (r < 2 || r > 36))
    return num(NAN);
  const char *p = s.o->str;
  while (isspace((unsigned char)*p))
    p++;
  int sign = *p == '-' ? -1 : 1;
  if (*p == '-' || *p == '+')
    p++;
  if ((r == 0 || r == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
    p += 2;
    r = 16;
  }
  if (!r)
    r = 10;
  const char *start = p;
  double x = 0;
  while (isalnum((unsigned char)*p)) {
    int digit = isdigit((unsigned char)*p)
                    ? *p - '0'
                    : tolower((unsigned char)*p) - 'a' + 10;
    if (digit >= (int)r)
      break;
    x = x * (int)r + digit;
    p++;
  }
  return num(start == p ? NAN : sign * x);
}
#define METHOD(obj, key, fn) install(c, obj, key, native(c, fn, key))
static V error_class(Ctx *c, const char *name, Native fn, V parent) {
  V p = object(c, parent);
  constructor(c, name, fn, p);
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
  install(c, g, "undefined", JS_UNDEFINED);
  install(c, g, "NaN", num(NAN));
  install(c, g, "Infinity", num(INFINITY));
  V obj = constructor(c, "Object", obj_new, o);
  METHOD(obj, "create", create);
  METHOD(obj, "keys", keys);
  METHOD(obj, "defineProperty", define_property);
  METHOD(o, "toString", obj_string);
  METHOD(o, "hasOwnProperty", has_own);
  constructor(c, "Function", fn_new, f);
  METHOD(f, "call", fn_call);
  METHOD(f, "apply", fn_apply);
  V arr = constructor(c, "Array", arr_new, a);
  METHOD(arr, "isArray", is_array);
  METHOD(a, "push", push);
  METHOD(a, "pop", pop);
  METHOD(a, "join", join);
  METHOD(a, "toString", join);
  METHOD(a, "map", map);
  METHOD(a, "filter", filter);
  METHOD(a, "forEach", each);
  METHOD(a, "reduce", reduce);
  METHOD(a, "slice", arr_slice);
  METHOD(a, "indexOf", arr_index);
  constructor(c, "String", str_new, s);
  constructor(c, "Boolean", bool_new, c->bool_proto);
  V number = constructor(c, "Number", num_new, c->number_proto);
  V primitives[] = {s, c->bool_proto, c->number_proto};
  for (int i = 0; i < 3; i++) {
    METHOD(primitives[i], "toString", primitive_string);
    METHOD(primitives[i], "valueOf", value_of);
  }
  METHOD(number, "isNaN", number_nan);
  METHOD(g, "isNaN", is_nan);
  METHOD(g, "parseInt", parse_integer);
  METHOD(s, "indexOf", str_index);
  METHOD(s, "lastIndexOf", str_last);
  METHOD(s, "includes", includes);
  METHOD(s, "slice", str_slice);
  METHOD(s, "split", split);
  METHOD(s, "trim", trim);
  METHOD(s, "toUpperCase", upper);
  METHOD(s, "toLowerCase", lower);
  V e = error_class(c, "Error", Error, o);
  install(c, e, "message", str(c, ""));
  METHOD(e, "toString", error_string);
  error_class(c, "TypeError", TypeError, e);
  error_class(c, "SyntaxError", SyntaxError, e);
  error_class(c, "ReferenceError", ReferenceError, e);
  error_class(c, "RangeError", RangeError, e);
  error_class(c, "InternalError", InternalError, e);
  V math = object(c, o);
  install(c, g, "Math", math);
  METHOD(math, "floor", floor_fn);
  METHOD(math, "ceil", ceil_fn);
  METHOD(math, "round", round_fn);
  METHOD(math, "min", minimum);
  METHOD(math, "max", maximum);
  METHOD(math, "abs", absolute);
  METHOD(math, "sqrt", root_fn);
  METHOD(math, "pow", power);
  install(c, math, "PI", num(acos(-1)));
  V performance = object(c, o);
  install(c, g, "performance", performance);
  METHOD(performance, "now", monotonic_now);
  V console = object(c, o);
  install(c, g, "console", console);
  METHOD(console, "log", print);
  METHOD(console, "warn", print);
  METHOD(console, "error", print);
  METHOD(g, "print", print);
}
