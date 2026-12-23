#include "code.h"
#include <math.h>
#include <string.h>

static const char *type(V v) {
  if (v.tag == OBJ && (v.o->code || v.o->native))
    return "function";
  static const char *types[] = {"undefined", "object", "boolean",  "number",
                                "string",    "object", "exception"};
  return types[v.tag];
}
int32_t integer(double x) {
  if (x >= INT32_MIN && x <= INT32_MAX)
    return (int32_t)x;
  if (!isfinite(x))
    return 0;
  return (int32_t)(uint32_t)(int64_t)fmod(trunc(x), 4294967296.);
}
// C disagrees on what 1 to an infinite or unknown power is.
double power(double x, double y) {
  return isnan(y) || (isinf(y) && fabs(x) == 1) ? NAN : pow(x, y);
}
const char *const op_text[] = {
    "+",          "-",   "*", "/", "%",  "**", "&",      "|",   "^",   "<<",
    ">>",         ">>>", "<", ">", "<=", ">=", "==",     "!=",  "===", "!==",
    "instanceof", "in",  "+", "-", "~",  "!",  "typeof", "void"};
V unary(Ctx *c, Op op, V x, int line) {
  if (op == OP_TYPEOF)
    return str(c, type(x));
  if (op == OP_VOID)
    return JS_UNDEFINED;
  if (op == OP_NOT)
    return boolean(!truth(x));
  if (!c->compat && x.tag != NUM)
    return JS_ThrowTypeError(c, "line %d: %s expects a number, got %s", line,
                             op_text[op - OP_ADD], type(x));
  double n = tonumber(c, x);
  return num(op == OP_BITNOT ? ~integer(n) : op == OP_NEG ? -n : n);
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
static V instance_of(Ctx *c, V a, V b) {
  if (!callable(b))
    return JS_ThrowTypeError(c, "invalid instanceof target");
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
static V has(Ctx *c, V a, V b) {
  if (b.tag != OBJ)
    return JS_ThrowTypeError(c, "invalid in target");
  Key key = value_key(c, a);
  return boolean(key.bits && has_key(c, b, key));
}
static V concat(Ctx *c, V a, V b) {
  a = tostring(c, a);
  b = tostring(c, b);
  if (a.tag != STR || b.tag != STR)
    return JS_EXCEPTION;
  if (a.o->len > SIZE_MAX - b.o->len)
    return JS_ThrowOutOfMemory(c);
  V v = string(c, NULL, a.o->len + b.o->len);
  if (v.tag == STR) {
    memcpy(v.o->str, a.o->str, a.o->len);
    v.o->len = append_text(v.o->str, a.o->len, b.o->str, b.o->len);
    v.o->str[v.o->len] = 0;
  }
  return v;
}
V binary(Ctx *c, Op op, V a, V b, int line) {
  switch (op) {
  case OP_EQ:
    return boolean(c->compat ? loose(c, a, b) : equal(a, b));
  case OP_NE:
    return boolean(!(c->compat ? loose(c, a, b) : equal(a, b)));
  case OP_SAME:
    return boolean(equal(a, b));
  case OP_NOT_SAME:
    return boolean(!equal(a, b));
  case OP_INSTANCEOF:
    return instance_of(c, a, b);
  case OP_IN:
    return has(c, a, b);
  default:
    break;
  }
  bool order = op >= OP_LT && op <= OP_GE;
  if (c->compat && (op == OP_ADD || order)) {
    if (a.tag == OBJ)
      a = primitive(c, a);
    if (b.tag == OBJ)
      b = primitive(c, b);
  }
  if (op == OP_ADD && ((a.tag == STR && b.tag == STR) ||
                       (c->compat && (a.tag == STR || b.tag == STR))))
    return concat(c, a, b);
  double x, y;
  if (order && a.tag == STR && b.tag == STR) {
    x = string_compare(a, b);
    y = 0;
  } else {
    if (!c->compat && (a.tag != NUM || b.tag != NUM))
      return JS_ThrowTypeError(c, "line %d: cannot apply %s to %s and %s", line,
                               op_text[op - OP_ADD], type(a), type(b));
    x = tonumber(c, a);
    y = tonumber(c, b);
  }
  switch (op) {
  case OP_ADD:
    return num(x + y);
  case OP_SUB:
    return num(x - y);
  case OP_MUL:
    return num(x * y);
  case OP_DIV:
    return num(x / y);
  case OP_MOD:
    return num(fmod(x, y));
  case OP_POW:
    return num(power(x, y));
  case OP_LT:
    return boolean(x < y);
  case OP_GT:
    return boolean(x > y);
  case OP_LE:
    return boolean(x <= y);
  case OP_GE:
    return boolean(x >= y);
  default:
    break;
  }
  int32_t i = integer(x), j = integer(y);
  switch (op) {
  case OP_AND:
    return num(i & j);
  case OP_OR:
    return num(i | j);
  case OP_XOR:
    return num(i ^ j);
  case OP_SHL:
    return num((int32_t)((uint32_t)i << (j & 31)));
  case OP_SHR:
    return num(i >> (j & 31));
  case OP_USHR:
    return num((uint32_t)i >> (j & 31));
  default:
    return JS_ThrowInternalError(c, "unknown operator %d", op);
  }
}
