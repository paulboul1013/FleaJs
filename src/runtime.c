#include "code.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef union {
  double align;
  size_t size;
} Header;
void *mem(Ctx *c, void *p, size_t n) {
  JSRuntime *rt = c->rt;
  Header *old = p ? (Header *)p - 1 : NULL;
  size_t prev = p ? old->size : 0;
  if (!n) {
    rt->used -= prev;
    free(old);
    return NULL;
  }
  if (n > SIZE_MAX - sizeof(Header))
    goto oom;
  size_t bytes = n + sizeof(Header);
  if (bytes > prev &&
      (rt->used > rt->limit || bytes - prev > rt->limit - rt->used))
    goto oom;
  Header *h = realloc(old, bytes);
  if (!h && bytes <= prev)
    return p; // still valid, only larger than asked
  if (!h)
    goto oom;
  rt->used = rt->used - prev + bytes;
  h->size = bytes;
  return h + 1;
oom:
  JS_ThrowOutOfMemory(c);
  return NULL;
}

JSRuntime *JS_NewRuntime(void) {
  JSRuntime *r = calloc(1, sizeof *r);
  if (r) {
    r->limit = SIZE_MAX;
    r->stack = 512 * 1024;
  }
  return r;
}
void JS_FreeRuntime(JSRuntime *r) { free(r); }
void JS_SetMemoryLimit(JSRuntime *r, size_t n) {
  r->limit = n ? n : SIZE_MAX;
  // The entry threshold was paced for the old limit.
  if (r->ctx)
    r->ctx->entry = 0;
}
void JS_SetMaxStackSize(JSRuntime *r, size_t n) { r->stack = n; }
void JS_UpdateStackTop(JSRuntime *r) { (void)r; }
void JS_SetInterruptHandler(JSRuntime *r, int (*fn)(JSRuntime *, void *),
                            void *data) {
  r->interrupt = fn;
  r->data = data;
}
void JS_ComputeMemoryUsage(JSRuntime *r, JSMemoryUsage *m) {
  m->malloc_size = m->memory_used_size = (int64_t)r->used;
}
void JS_SetContextOpaque(Ctx *c, void *p) { c->opaque = p; }
void *JS_GetContextOpaque(Ctx *c) { return c->opaque; }

bool tick(Ctx *c) {
  if (c->failed)
    return false;
  if ((c->ticks++ & 255) == 0 && c->rt->interrupt &&
      c->rt->interrupt(c->rt, c->rt->data)) {
    JS_ThrowInternalError(c, "interrupted");
    c->fatal = true;
    JS_SetUncatchableError(c, c->error);
    return false;
  }
  return true;
}
static bool heap(V v) { return v.tag == OBJ || v.tag == STR; }
V root(V v) {
  if (heap(v))
    v.o->roots++;
  return v;
}
V JS_DupValue(Ctx *c, V v) {
  (void)c;
  return root(v);
}
void JS_FreeValue(Ctx *c, V v) {
  (void)c;
  if (heap(v) && v.o->roots)
    v.o->roots--;
}
static void mark(Obj **work, V v) {
  if (!heap(v) || v.o->marked)
    return;
  v.o->marked = true;
  v.o->gray = *work;
  *work = v.o;
}
static void sweep(Ctx *c) {
  Obj **p = &c->objects, *names = NULL;
  size_t name_count = 0;
  while (*p) {
    Obj *o = *p;
    if (o->marked) {
      o->marked = false;
      if (o->interned) {
        o->gray = names;
        names = o;
        name_count++;
      }
      p = &o->next;
      continue;
    }
    *p = o->next;
    mem(c, o->slots, 0);
    mem(c, o->props, 0);
    if (o->code)
      o->code->owner->refs--;
    mem(c, o, 0);
  }
  keep_names(c, names, name_count);
}
static void mark_key(Key key) {
  if (!is_index(key))
    key_name(key)->marked = true;
}
// Host entry boundaries are safe points. During callbacks a suspended
// interpreter may still own unrooted temporaries.
void flea_gc(Ctx *c) {
  if (c->depth)
    return;
  collect(c, NULL, NULL, 0);
  // Only here is everything left alive known to outlive the call. Garbage kept
  // for the next entry is pinned by nested runs, so keep it to a sliver of the
  // room below the memory limit.
  JSRuntime *rt = c->rt;
  size_t room = rt->limit > rt->used ? (rt->limit - rt->used) / 16 : 0;
  size_t margin = c->threshold - rt->used;
  c->entry = rt->used + (margin < room ? margin : room);
}
void collect(Ctx *c, Obj *boundary, V *stack, int sp) {
  Obj *work = NULL;
  for (Obj *o = boundary; o; o = o->next)
    mark(&work, (V){.tag = OBJ, .o = o});
  for (int i = 0; i < sp; i++)
    mark(&work, stack[i]);
  V fixed[] = {c->global,       c->object_proto,   c->array_proto,
               c->string_proto, c->function_proto, c->number_proto,
               c->bool_proto,   c->regex_proto,    c->error,
               c->oom};
  for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++)
    mark(&work, fixed[i]);
  mark_key(c->length);
  for (Obj *o = c->objects; o; o = o->next)
    if (o->roots)
      mark(&work, (V){.tag = OBJ, .o = o});
  while (work) {
    Obj *o = work;
    work = o->gray;
    mark(&work, o->proto);
    mark(&work, o->env);
    mark(&work, o->self);
    for (int i = 0; i < o->count; i++) {
      Prop *p = o->props + i;
      mark_key(p->key);
      mark(&work, p->value);
      mark(&work, p->get);
      mark(&work, p->set);
    }
  }
  mem(c, c->wide, 0);
  c->wide = NULL;
  c->wide_owner = NULL;
  sweep(c);
  Code **link = &c->codes;
  while (*link) {
    Code *entry = *link;
    if (entry->refs) {
      link = &entry->next;
      continue;
    }
    *link = entry->next;
    free_code(c, entry);
  }
  size_t margin = c->rt->used + 65536;
  if (margin > 8 * 1024 * 1024)
    margin = 8 * 1024 * 1024;
  c->threshold = c->rt->used + margin;
}
Ctx *JS_NewContext(JSRuntime *r) { return flea_new_context(r, FLEA_STRICT); }
Ctx *flea_new_context(JSRuntime *r, FleaMode mode) {
  if (!r || r->ctx)
    return NULL;
  Ctx *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  r->ctx = c;
  c->rt = r;
  c->compat = mode == FLEA_COMPAT;
  c->length = make_key(c, "length");
  c->oom = str(c, "InternalError: out of memory");
  c->object_proto = object(c, JS_NULL);
  c->global = object(c, c->object_proto);
  c->function_proto = object(c, c->object_proto);
  c->array_proto = object(c, c->object_proto);
  c->string_proto = object(c, c->object_proto);
  c->number_proto = object(c, c->object_proto);
  c->bool_proto = object(c, c->object_proto);
  c->regex_proto = object(c, c->object_proto);
  if (!c->failed)
    builtins(c);
  if (!c->failed)
    codecs(c);
  if (!c->failed) {
    fail(c, "InternalError", "out of memory");
    if (c->error.tag == OBJ) {
      c->oom = c->error;
      c->error = JS_UNDEFINED;
      c->failed = false;
    }
  }
  put(c, c->global, "globalThis", c->global);
  if (c->failed) {
    JS_FreeContext(c);
    return NULL;
  }
  flea_gc(c);
  return c;
}
void JS_FreeContext(Ctx *c) {
  if (!c)
    return;
  for (Obj *o = c->objects; o; o = o->next)
    o->code = NULL;
  while (c->codes) {
    Code *code = c->codes;
    c->codes = code->next;
    free_code(c, code);
  }
  sweep(c);
  mem(c, c->wide, 0);
  mem(c, c->names, 0);
  c->rt->ctx = NULL;
  free(c);
}
V JS_ThrowOutOfMemory(Ctx *c) {
  c->failed = true;
  c->error = c->oom;
  return JS_EXCEPTION;
}
static V errorv(Ctx *c, const char *kind, const char *fmt, va_list ap) {
  if (c->failed)
    return JS_EXCEPTION;
  char buf[768];
  vsnprintf(buf, sizeof buf, fmt, ap);
  Prop *ctor = own(c, c->global, kind);
  if (!ctor)
    ctor = own(c, c->global, "Error");
  Prop *proto = ctor ? own(c, ctor->value, "prototype") : NULL;
  V e = object(c, proto ? proto->value : c->object_proto);
  put(c, e, "name", str(c, kind));
  put(c, e, "message", str(c, buf));
  if (!c->failed) {
    c->error = e;
    c->failed = true;
  }
  return JS_EXCEPTION;
}
V fail(Ctx *c, const char *kind, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  V v = errorv(c, kind, fmt, ap);
  va_end(ap);
  return v;
}
#define ERROR_FN(fn, kind)                                                     \
  V fn(Ctx *c, const char *fmt, ...) {                                         \
    va_list ap;                                                                \
    va_start(ap, fmt);                                                         \
    V v = errorv(c, kind, fmt, ap);                                            \
    va_end(ap);                                                                \
    return v;                                                                  \
  }
ERROR_FN(JS_ThrowTypeError, "TypeError")
ERROR_FN(JS_ThrowPlainError, "Error")
ERROR_FN(JS_ThrowInternalError, "InternalError")
bool JS_IsUncatchableError(V v) { return heap(v) && v.o->uncatchable; }
void JS_SetUncatchableError(Ctx *c, V v) {
  (void)c;
  if (heap(v))
    v.o->uncatchable = true;
}
V JS_Throw(Ctx *c, V v) {
  c->error = v;
  c->failed = true;
  c->fatal = JS_IsUncatchableError(v);
  JS_FreeValue(c, v);
  return JS_EXCEPTION;
}
V JS_GetException(Ctx *c) {
  V v = c->error;
  c->error = JS_UNDEFINED;
  c->failed = c->fatal = false;
  return root(v);
}
V JS_GetGlobalObject(Ctx *c) { return root(c->global); }
V JS_NewArray(Ctx *c) { return root(array(c)); }
V JS_NewString(Ctx *c, const char *s) { return root(str(c, s)); }
V JS_NewInt32(Ctx *c, int32_t n) {
  (void)c;
  return num(n);
}
V JS_NewInt64(Ctx *c, int64_t n) {
  (void)c;
  return num((double)n);
}
V JS_NewCFunction(Ctx *c, Native fn, const char *name, int argc) {
  V v = native(c, fn, name);
  if (v.tag == OBJ) {
    v.o->host = true;
    put(c, v, "length", num(argc));
  }
  return root(v);
}
V JS_GetPropertyStr(Ctx *c, V v, const char *key) {
  return root(get(c, v, key));
}
int JS_SetPropertyStr(Ctx *c, V v, const char *key, V x) {
  int ret = put(c, v, key, x);
  JS_FreeValue(c, x);
  return ret;
}
int JS_SetPropertyUint32(Ctx *c, V v, uint32_t i, V x) {
  Key key = index_key(c, i);
  int ret = key.bits ? put_key(c, v, key, x) : -1;
  JS_FreeValue(c, x);
  return ret;
}
V JS_Call(Ctx *c, V fn, V self, int argc, V *args) {
  if (c->rt->used > c->entry)
    flea_gc(c);
  return root(call(c, fn, self, argc, args));
}
V JS_Eval(Ctx *c, const char *s, size_t len, const char *name, int flags) {
  (void)flags;
  if (c->rt->used > c->entry)
    flea_gc(c);
  Code *code = compile(c, s, len, name);
  if (!code)
    return JS_EXCEPTION;
  code->refs++;
  code->next = c->codes;
  c->codes = code;
  c->depth++;
  V result = run(c, code, c->global, c->global, JS_UNDEFINED, 0, NULL);
  c->depth--;
  code->refs--;
  return root(result);
}
