#ifndef INTERNAL_H
#define INTERNAL_H
#include "flea.h"
typedef JSValue V;
typedef JSContext Ctx;
// A property key is an array index, or a name: the one string shared by every
// use of that text. Equal keys have equal bits.
typedef struct {
  uint64_t bits;
} Key;
#define NO_KEY ((Key){0})
static inline bool is_index(Key k) { return k.bits & 1; }
static inline uint32_t key_index(Key k) { return (uint32_t)(k.bits >> 1); }
static inline Obj *key_name(Key k) { return (Obj *)(uintptr_t)k.bits; }
static inline Key name_key(Obj *name) { return (Key){(uintptr_t)name}; }
typedef struct Prop {
  Key key;
  V value, get, set;
  // Not enumerable, not writable, not configurable, has get and set. A
  // constant is a const variable, which always throws when assigned.
  bool hidden, readonly, fixed, accessor, constant;
  bool lexical; // a variable of a script, declared by let or const
} Prop;
// A variable has null for a getter until its declaration runs, so that reading
// it takes one test for both.
static inline bool is_unset(const Prop *p) { return p->get.tag == NIL; }
typedef struct Code Code;
enum {
  PLAIN_OBJECT,
  ARGUMENTS_OBJECT,
  BOX_OBJECT,
  ERROR_OBJECT,
  REGEX_OBJECT,
  MATH_OBJECT,
  JSON_OBJECT,
  CHANGED_FUNCTION // its name and length are ordinary properties now
};
struct Obj {
  Obj *next;
  bool marked, array, uncatchable, host, interned;
  bool fixed_length; // of an array
  unsigned char kind;
  Obj *gray;
  int *slots;
  int roots;
  union {
    unsigned hash; // of an interned string
    int arity;     // of a native function, which keeps its name as self
  };
  char *str;
  size_t len;
  Prop *props;
  int count;
  union {
    int cap;
    int units; // of a string: its length and one more, once counted
  };
  V proto;
  Native native;
  union {
    Code *code;
    struct Symbol *symbol; // of a name, while compiling: what declares it here
  };
  V env, self;
};
struct JSContext {
  JSRuntime *rt;
  V global, unset; // names of scripts whose let or const has not run yet
  V object_proto, array_proto, string_proto, function_proto, number_proto,
      bool_proto, regex_proto, error;
  bool compat, failed, fatal;
  void *opaque;
  Obj *objects;
  Code *codes;
  Obj **names; // hash table of interned strings, held weakly
  size_t name_cap, name_count;
  Key length, name;
  // Variables that hold this in the constructor of a subclass, and the object
  // that a method belongs to.
  Key self, home;
  Obj *wide_owner; // the string last searched as UTF-16, until collection
  uint16_t *wide;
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
// Give the new length. Out needs room for all of the text, or four bytes.
size_t append_text(char *out, size_t len, const char *, size_t);
size_t append_char(char *out, size_t len, int code_point);
bool blank(int unit);
int space(const char *); // bytes of white space or line break at the start
const char *skip_space(const char *);
const char *trim_space(const char *start, const char *end);
V change_case(Ctx *, V text, bool up);
int fold(int unit); // equal for units that differ only in case
// Report what the units from low to high fold to, apart from themselves.
void fold_range(int low, int high, void (*)(void *, int, int), void *);
int digit(int); // 36 if not one
double scan_number(const char **);
double string_number(V);
double integer_prefix(Ctx *, V text, int radix); // 0 to detect the radix
V number_string(Ctx *, double, int radix);
double power(double, double);
int32_t integer(double); // as the bitwise operators see it
V array(Ctx *);
Obj *intern(Ctx *, const char *, size_t); // text must not spell an index
void keep_names(Ctx *, Obj *live, size_t count);
// These give NO_KEY on failure, and find_key also when the name is not in use.
Key index_key(Ctx *, size_t);
Key find_key(Ctx *, const char *);
Key make_key(Ctx *, const char *);
Key value_key(Ctx *, V);
enum { KEY_CHARS = 16 };
const char *key_chars(Key, char buf[KEY_CHARS]);
V key_string(Ctx *, Key);
V get(Ctx *, V, const char *);
V get_key(Ctx *, V, Key);
V get_above(Ctx *, V from, Key, V self); // what self inherits from there
int put(Ctx *, V, const char *, V);
int put_key(Ctx *, V, Key, V);
int put_above(Ctx *, V from, Key, V self, V);
void add_element(Ctx *, V array, size_t, V); // whatever its prototype says
Prop *own(Ctx *, V, const char *);
Prop *own_key(V, Key);
Prop *define(Ctx *, V, const char *);
Prop *define_key(Ctx *, V, Key);
Prop *lookup(Ctx *, V, Key);
V prototype(Ctx *, V);
V unbox(V); // the primitive inside an object such as new Number(1)
bool has_own_key(Ctx *, V, Key);
bool has_key(Ctx *, V, Key);
Key *own_keys(Ctx *, V, size_t *count); // enumerable; free with mem
V own_names(Ctx *, V);                  // the same, as an array of strings
double array_length(Ctx *, V);          // or -1 after throwing
V items(Ctx *, V); // what for-of walks: v or an array made from it
void add_items(Ctx *, V array, V items, size_t start);
V all_names(Ctx *, V); // with the inherited ones, remembering the object
int refuse(Ctx *, const char *fmt, Key); // 0, or -1 after throwing if strict
static inline bool callable(V v) {
  return v.tag == OBJ && (v.o->native || v.o->code);
}
V call(Ctx *, V fn, V self, int argc, V *args);
V construct(Ctx *, V fn, V self, int argc, V *args); // calls a class too
typedef V Caller(Ctx *, V fn, V self, int argc, V *args);
V apply(Ctx *, Caller *, V fn, V self, V args); // an array or like one
V native(Ctx *, Native, const char *name, int arity);
V object_new(Ctx *, V self, int argc, V *args); // the function Object
void change_function(Ctx *, V); // before its name or length may change
V make_error(Ctx *, const char *kind, V message);
V tostring(Ctx *, V);
V primitive(Ctx *, V);
double tonumber(Ctx *, V);
bool truth(V);
bool equal(V, V);
void *mem(Ctx *, void *,
          size_t); // realloc, 0 frees, NULL on OOM with failed set
V root(V);
int del(Ctx *, V, Key);
V fail(Ctx *, const char *, const char *, ...);
V run(Ctx *, Code *, V, V, V, int, V *);
struct JSRuntime {
  size_t used, limit, stack;
  Ctx *ctx;
  int (*interrupt)(JSRuntime *, void *);
  void *data;
};
bool interrupted(Ctx *); // by the host, which ends the script
// Take this before each step that a script can repeat.
static inline bool tick(Ctx *c) {
  return !c->failed && (c->ticks++ & 255 || !interrupted(c));
}
void collect(Ctx *, Obj *, V *, int);
void builtins(Ctx *);
void codecs(Ctx *);
void install(Ctx *, V obj, const char *key, V value); // not enumerable
V regex_new(Ctx *, V source, V flags);
V regex_split(Ctx *, V text, V regex, uint32_t limit);
Code *compile(Ctx *, const char *, size_t, const char *);
void free_code(Ctx *, Code *);
#endif
