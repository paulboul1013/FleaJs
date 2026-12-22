#ifndef INTERNAL_H
#define INTERNAL_H
#include "flea.h"
typedef JSValue V;
typedef JSContext Ctx;
typedef struct Prop {
  char *key;
  V value, get, set;
  bool hidden, constant;
} Prop;
typedef struct Code Code;
struct Obj {
  Obj *next;
  bool marked, array, uncatchable, host;
  Obj *gray;
  int *slots;
  int roots;
  char *str;
  size_t len;
  Prop *props;
  int count, cap;
  V proto;
  Native native;
  Code *code;
  V env, self;
};
struct JSContext {
  JSRuntime *rt;
  V global, object_proto, array_proto, string_proto, function_proto,
      number_proto, bool_proto, error;
  bool compat, failed, fatal;
  void *opaque;
  Obj *objects;
  Code *codes;
  unsigned depth, ticks;
  size_t threshold, entry; // collect above these in a run, at host entry
  V oom;
};
static inline V num(double n) { return (V){.tag = NUM, .n = n}; }
static inline V boolean(bool b) { return (V){.tag = BOOL, .n = b}; }
V object(Ctx *, V proto);
V string(Ctx *, const char *, size_t);
V str(Ctx *, const char *);
typedef struct {
  const unsigned char *p, *end;
  int low;
} Units;
Units units(V);
int next_unit(Units *);
size_t unit_length(V);
V take_units(Ctx *, Units *, size_t);
int string_compare(V, V);
V array(Ctx *);
V get(Ctx *, V, const char *);
int put(Ctx *, V, const char *, V);
Prop *lookup(Ctx *, V, const char *);
Prop *own(V, const char *);
Prop *define(Ctx *, V, const char *);
V call(Ctx *, V fn, V self, int argc, V *args);
V native(Ctx *, Native, const char *);
V tostring(Ctx *, V);
V primitive(Ctx *, V);
V property_key(Ctx *, V);
V key_text(Ctx *, const char *);
double tonumber(Ctx *, V);
bool truth(V);
bool equal(V, V);
bool tick(Ctx *);
void *mem(Ctx *, void *,
          size_t); // realloc, 0 frees, NULL on OOM with failed set
V root(V);
int del(Ctx *, V, const char *);
V fail(Ctx *, const char *, const char *, ...);
V unary(Ctx *, const char *, V, int);
V binary(Ctx *, const char *, V, V, int);
V run(Ctx *, Code *, V, V, V, int, V *);
struct JSRuntime {
  size_t used, limit, stack;
  Ctx *ctx;
  int (*interrupt)(JSRuntime *, void *);
  void *data;
};
void collect(Ctx *, Obj *, V *, int);
void builtins(Ctx *);
void codecs(Ctx *);
V regex_new(Ctx *, const char *pattern, const char *flags);
V regex_split(Ctx *, V text, V regex);
Code *compile(Ctx *, const char *, size_t, const char *);
void free_code(Ctx *, Code *);
#endif
