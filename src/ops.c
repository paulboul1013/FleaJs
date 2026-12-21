#include "internal.h"
#include <math.h>
#include <string.h>

static const char *type(V v) {
  if (v.tag == OBJ && (v.o->code || v.o->native))
    return "function";
  static const char *types[] = {"undefined", "object", "boolean",  "number",
                                "string",    "object", "exception"};
  return types[v.tag];
}
static int32_t integer(double x) {
  if (!isfinite(x))
    return 0;
  return (int32_t)(uint32_t)(int64_t)fmod(trunc(x), 4294967296.);
}
#define IS(s) (!strcmp(op, s))
V unary(Ctx *c, const char *op, V x, int line) {
  if (IS("typeof"))
    return str(c, type(x));
  if (IS("void"))
    return JS_UNDEFINED;
  if (IS("!"))
    return boolean(!truth(x));
  if (!c->compat && x.tag != NUM)
    return JS_ThrowTypeError(c, "line %d: %s expects a number, got %s", line,
                             op, type(x));
  double n = tonumber(c, x);
  return num(IS("~") ? ~integer(n) : IS("-") ? -n : n);
}
static bool loose(Ctx *c, V a, V b) {
  if (a.tag == b.tag)
    return equal(a, b);
  if (a.tag <= NIL || b.tag <= NIL)
    return a.tag <= NIL && b.tag <= NIL;
  if (a.tag == OBJ)
    a = primitive(c, a);
  if (b.tag == OBJ)
    b = primitive(c, b);
  if (a.tag == STR && b.tag == STR)
    return equal(a, b);
  return tonumber(c, a) == tonumber(c, b);
}
V binary(Ctx *c, const char *op, V a, V b, int line) {
  if (IS("===") || IS("!==") || IS("==") || IS("!=")) {
    bool same = c->compat && strlen(op) == 2 ? loose(c, a, b) : equal(a, b);
    return boolean(same != (*op == '!'));
  }
  if (IS("instanceof")) {
    V p = get(c, b, "prototype");
    if (p.tag != OBJ)
      return JS_ThrowTypeError(c, "invalid instanceof target");
    for (int i = 0; i < 512 && a.tag == OBJ; i++) {
      a = a.o->proto;
      if (equal(a, p))
        return boolean(true);
    }
    return boolean(false);
  }
  if (IS("in")) {
    if (b.tag != OBJ)
      return JS_ThrowTypeError(c, "invalid in target");
    V key = property_key(c, a);
    return boolean(key.tag == STR &&
                   (lookup(c, b, key.o->str) ||
                    (b.o->array && !strcmp(key.o->str, "length"))));
  }
  bool order = IS("<") || IS(">") || IS("<=") || IS(">=");
  if (c->compat && (IS("+") || order)) {
    if (a.tag == OBJ)
      a = primitive(c, a);
    if (b.tag == OBJ)
      b = primitive(c, b);
  }
  if (IS("+") && ((a.tag == STR && b.tag == STR) ||
                  (c->compat && (a.tag == STR || b.tag == STR)))) {
    a = tostring(c, a);
    b = tostring(c, b);
    if (a.tag != STR || b.tag != STR)
      return JS_EXCEPTION;
    if (a.o->len > SIZE_MAX - b.o->len)
      return JS_ThrowOutOfMemory(c);
    V v = string(c, NULL, a.o->len + b.o->len);
    if (v.tag == STR) {
      memcpy(v.o->str, a.o->str, a.o->len);
      memcpy(v.o->str + a.o->len, b.o->str, b.o->len);
    }
    return v;
  }
  double x, y;
  if (order && a.tag == STR && b.tag == STR) {
    x = string_compare(a, b);
    y = 0;
  } else {
    if (!c->compat && (a.tag != NUM || b.tag != NUM))
      return JS_ThrowTypeError(c, "line %d: cannot apply %s to %s and %s", line,
                               op, type(a), type(b));
    x = tonumber(c, a);
    y = tonumber(c, b);
  }
  if (IS("+"))
    return num(x + y);
  if (IS("-"))
    return num(x - y);
  if (IS("*"))
    return num(x * y);
  if (IS("/"))
    return num(x / y);
  if (IS("%"))
    return num(fmod(x, y));
  if (IS("**"))
    return num(pow(x, y));
  if (IS("<"))
    return boolean(x < y);
  if (IS(">"))
    return boolean(x > y);
  if (IS("<="))
    return boolean(x <= y);
  if (IS(">="))
    return boolean(x >= y);
  int32_t i = integer(x), j = integer(y);
  if (IS("&"))
    return num(i & j);
  if (IS("|"))
    return num(i | j);
  if (IS("^"))
    return num(i ^ j);
  if (IS("<<"))
    return num((int32_t)((uint32_t)i << (j & 31)));
  if (IS(">>"))
    return num(i >> (j & 31));
  if (IS(">>>"))
    return num((uint32_t)i >> (j & 31));
  return JS_ThrowInternalError(c, "unknown operator %s", op);
}
