#include "code.h"
#include <string.h>

// What only classes need stays out of run(), which is slower the more it holds.
#ifdef __GNUC__
#define APART static __attribute__((noinline))
#else
#define APART static
#endif

static V scope(Ctx *c, V outer) {
  V v = object(c, JS_NULL);
  if (v.tag == OBJ)
    v.o->env = outer;
  return v;
}
// Declare names that must not be used until their DEF has run.
static void declare(Ctx *c, V env, Obj **names) {
  for (; names && *names; names++) {
    Prop *p = define_key(c, env, name_key(*names));
    if (!p)
      return;
    *p = (Prop){.key = p->key, .get = JS_NULL, .hidden = p->hidden};
  }
}
// Scripts share the global object. None may repeat a let or const, or use them
// for a property that is there to stay.
static void declare_script(Ctx *c, Code *code) {
  for (int i = 0; i < 2; i++)
    for (Obj **name = i ? code->vars : code->names; name && *name; name++) {
      Prop *p = own_key(c->global, name_key(*name));
      if (own_key(c->unset, name_key(*name)) ||
          (p && (p->lexical || (!i && p->fixed)))) {
        fail(c, "SyntaxError", "Identifier '%s' has already been declared",
             (*name)->str);
        return;
      }
    }
  declare(c, c->unset, code->names);
}
// The global object is the outermost scope, but the names that scripts declare
// come before it.
static Prop *global_variable(Ctx *c, Key name) {
  Prop *p = c->unset.o->count ? own_key(c->unset, name) : NULL;
  if (!p)
    p = own_key(c->global, name);
  return p ? p : lookup(c, c->global, name);
}
static void check_set(Ctx *c, Prop *p) {
  if (!p || !is_unset(p))
    return;
  if (p->key.bits == c->self.bits)
    fail(c, "ReferenceError",
         "Must call super constructor in derived class before accessing 'this' "
         "or returning from derived constructor");
  else
    fail(c, "ReferenceError", "Cannot access '%s' before initialization",
         key_name(p->key)->str);
}
static V resolve(Ctx *c, V env, Key name) {
  Prop *p = NULL;
  for (Obj *global = c->global.o; env.o != global; env = env.o->env)
    if ((p = own_key(env, name)))
      break;
  if (!p) {
    p = global_variable(c, name);
    env = p ? c->global : JS_UNDEFINED;
  }
  check_set(c, p);
  return env;
}
static Prop *variable(Ctx *c, V env, Key name) {
  Prop *p;
  for (Obj *global = c->global.o; env.o != global; env = env.o->env)
    if ((p = own_key(env, name)))
      return p;
  return global_variable(c, name);
}
// Run a DEF. The value becomes that of a parameter if a variable is named so.
static void set_up(Ctx *c, Code *code, V env, const Ins *in, V *value) {
  Key key = name_key(in->literal);
  if (in->i == 3) {
    if (own_key(env, key))
      return;
    Prop *param = code->split ? own_key(env.o->env, key) : NULL;
    if (param)
      *value = param->value;
  }
  bool lexical = in->i < 2 && env.o == c->global.o;
  if (lexical)
    del(c, c->unset, key);
  Prop *p = define_key(c, env, key);
  if (!p)
    return;
  if (p->constant)
    JS_ThrowTypeError(c, "constant '%s' redeclared", in->literal->str);
  else if ((p->accessor || p->readonly) && in->i == 2)
    put_key(c, env, key, *value); // a global that is not a plain variable
  else
    *p = (Prop){.key = key,
                .value = *value,
                .hidden = p->hidden,
                .constant = in->i == 1,
                .lexical = lexical || p->lexical};
}
static V closure(Ctx *c, Code *code, V env, V self) {
  V fn = object(c, c->function_proto);
  if (fn.tag != OBJ)
    return JS_EXCEPTION;
  code->owner->refs++;
  fn.o->code = code;
  fn.o->env = env;
  if (code->role == ARROW)
    fn.o->self = self;
  else if (code->role < METHOD) {
    V proto = object(c, c->object_proto);
    install(c, proto, "constructor", fn);
    Prop *p = define(c, fn, "prototype");
    if (p) {
      p->value = proto;
      p->hidden = p->fixed = true;
    }
  }
  return fn;
}
static void define_field(Ctx *c, V v, Key key, V x) {
  Prop *p = c->failed || !key.bits ? NULL : define_key(c, v, key);
  if (p)
    *p = (Prop){.key = p->key, .value = x};
}
// Give a property a getter or a setter. It keeps the other one of the two.
static void define_accessor(Prop *p, bool set, V fn) {
  if (!p->accessor)
    *p = (Prop){.key = p->key, .accessor = true};
  *(set ? &p->set : &p->get) = fn;
}
static void copy_fields(Ctx *c, V to, V from, V *except, int n) {
  if (from.tag <= NIL)
    return;
  size_t count;
  Key *keys = own_keys(c, from, &count);
  for (size_t i = 0; i < count && !c->failed; i++) {
    bool skip = !has_own_key(c, from, keys[i]); // a getter may remove others
    for (int j = 0; j < n; j++)
      skip |= value_key(c, except[j]).bits == keys[i].bits;
    if (!skip)
      define_field(c, to, keys[i], get_key(c, from, keys[i]));
  }
  mem(c, keys, 0);
}
// Name a function by the computed key it is stored under.
static void name_closure(Ctx *c, V fn, const char *prefix, Key key) {
  if (!key.bits || !callable(fn) || !fn.o->code || fn.o->code->name ||
      fn.o->kind == CHANGED_FUNCTION)
    return;
  change_function(c, fn);
  V name = binary(c, OP_ADD, str(c, prefix), key_string(c, key), 0);
  if (!c->failed)
    own_key(fn, c->name)->value = name;
}
static inline V invoke(Ctx *c, V fn, V self, int argc, V *args, bool making) {
  if (c->failed)
    return JS_EXCEPTION;
  if (fn.tag != OBJ || (!fn.o->native && !fn.o->code))
    return JS_ThrowTypeError(c, "value is not a function");
  if (c->depth >= 256 || c->depth >= c->rt->stack / 2048)
    return fail(c, "RangeError", "stack overflow");
  c->depth++;
  V v;
  if (fn.o->native) {
    v = fn.o->native(c, self, argc, args);
    if (fn.o->host)
      JS_FreeValue(c, v);
  } else {
    Code *code = fn.o->code;
    if (code->role == ARROW)
      self = fn.o->self;
    else if ((self.tag == UNDEF || self.tag == NIL) && !code->strict)
      self = c->global;
    if ((code->role == CLASS || code->role == SUBCLASS) && !making)
      v = JS_ThrowTypeError(
          c, "Class constructor %s cannot be invoked without 'new'",
          code->name ? code->name->str : "");
    else
      v = run(c, code, fn.o->env, self, fn, argc, args);
  }
  c->depth--;
  return c->failed ? JS_EXCEPTION : v;
}
V call(Ctx *c, V fn, V self, int argc, V *args) {
  return invoke(c, fn, self, argc, args, false);
}
// A private name is a string that is not the shared one for its text, so no
// other key equals it. What it holds is hidden and belongs to the object alone.
static Prop *find_private(Ctx *c, V v, Key key, const char *use) {
  Prop *p = c->failed ? NULL : own_key(v, key);
  if (!p)
    JS_ThrowTypeError(
        c,
        "Cannot %s private member %s of an object whose class did not "
        "declare it",
        use, key_name(key)->str);
  return p;
}
static void add_private(Ctx *c, V v, Prop private) {
  if (own_key(v, private.key)) {
    JS_ThrowTypeError(c, "Cannot initialize %s twice on the same object",
                      key_name(private.key)->str);
    return;
  }
  Prop *p = define_key(c, v, private.key);
  if (p)
    *p = private;
}
// Give a new object the private methods of its class, which are kept by the
// function that sets the fields, and call that.
static void set_fields(Ctx *c, V class, V self) {
  V fields = class.o->self;
  if (fields.tag != OBJ)
    return;
  for (int i = 0; i < fields.o->count && !c->failed; i++)
    add_private(c, self, fields.o->props[i]);
  call(c, fields, self, 0, NULL);
}
// Give self, or the object that the constructor returns instead.
V construct(Ctx *c, V fn, V self, int argc, V *args) {
  if (fn.o->code && fn.o->code->role == CLASS)
    set_fields(c, fn, self);
  if (c->failed)
    return JS_EXCEPTION;
  // What is built in only knows its own prototype, not that of a subclass.
  V proto = self.o->proto;
  Prop *known = fn.o->native && !fn.o->host ? own(c, fn, "prototype") : NULL;
  bool subclass = known && !equal(known->value, proto);
  if (subclass)
    self.o->proto = known->value;
  V x = invoke(c, fn, self, argc, args, true);
  if (x.tag != OBJ || (subclass && fn.o->native == object_new))
    x = self;
  if (subclass)
    self.o->proto = x.o->proto = proto;
  return c->failed ? JS_EXCEPTION : x;
}
static bool constructs(Ctx *c, V fn) {
  if (!callable(fn))
    return false;
  return fn.o->code ? fn.o->code->role < METHOD
                    : fn.o->host || own(c, fn, "prototype");
}
// Compatible mode leaves out errors that code in a class still expects.
APART void cannot_change(Ctx *c, Key key) {
  JS_ThrowTypeError(c, "cannot change '%s'",
                    key_chars(key, (char[KEY_CHARS]){0}));
}
static inline void insist(Ctx *c, const Ins *in, int changed, Key key) {
  if (!changed && in->strict)
    cannot_change(c, key);
}
// Where super looks things up.
static V above(Ctx *c, V env) {
  return variable(c, env, c->home)->value.o->proto;
}
APART V find_special(Ctx *c, V env, int how, V base, Key key) {
  if (how == PRIVATE) {
    Prop *p = find_private(c, base, key, "read");
    if (!p)
      return JS_EXCEPTION;
    if (!p->accessor)
      return p->value;
    return p->get.tag == OBJ
               ? call(c, p->get, base, 0, NULL)
               : JS_ThrowTypeError(c, "'%s' was defined without a getter",
                                   key_name(key)->str);
  }
  return get_above(c, above(c, env), key, base);
}
// Most lookups are ordinary, so they go straight to the object.
static inline V find(Ctx *c, V env, int how, V base, Key key) {
  return how ? find_special(c, env, how, base, key) : get_key(c, base, key);
}
APART void change_special(Ctx *c, const Ins *in, V env, int how, V base,
                          Key key, V x) {
  if (how == ABOVE) {
    insist(c, in, put_above(c, above(c, env), key, base, x), key);
    return;
  }
  Prop *p = find_private(c, base, key, "write");
  if (!p)
    return;
  if (p->accessor && p->set.tag == OBJ)
    call(c, p->set, base, 1, &x);
  else if (p->accessor || p->readonly)
    JS_ThrowTypeError(c, "'%s' cannot be assigned", key_name(key)->str);
  else
    p->value = x;
}
static inline void change(Ctx *c, const Ins *in, V env, int how, V base,
                          Key key, V x) {
  if (how)
    change_special(c, in, env, how, base, key, x);
  else
    insist(c, in, put_key(c, base, key, x), key);
}
// Make a class, which extends the parent if there is one.
static V make_class(Ctx *c, Code *code, V env, V *extended) {
  V above = c->object_proto, parent = extended ? *extended : JS_NULL;
  if (extended && parent.tag == NIL)
    above = JS_NULL;
  else if (extended) {
    if (!constructs(c, parent))
      return JS_ThrowTypeError(
          c, "class extends a value that is not a constructor or null");
    above = get(c, parent, "prototype");
    if (above.tag != OBJ && above.tag != NIL)
      return JS_ThrowTypeError(c, "class extends a value without a prototype");
  }
  V class = closure(c, code, env, JS_UNDEFINED);
  Prop *p = own(c, class, "prototype");
  if (!p)
    return JS_EXCEPTION;
  p->readonly = true;
  p->value.o->proto = above;
  if (parent.tag == OBJ)
    class.o->proto = parent;
  return class;
}
// In the constructor of a subclass, this is a variable. Until super() has run,
// it is unset and holds a new object, which is read-only once the parent had
// it: another try makes another. Its setter is the class.
static V call_super(Ctx *c, V env, int argc, V *args, V *list) {
  Prop *this = variable(c, env, c->self);
  V parent = this->set.o->proto;
  if (!constructs(c, parent))
    return JS_ThrowTypeError(c, "super is not a constructor");
  V made = this->readonly ? object(c, this->value.o->proto) : this->value;
  this->readonly = true;
  made = list ? apply(c, construct, parent, made, *list)
              : construct(c, parent, made, argc, args);
  if (c->failed)
    return JS_EXCEPTION;
  this = variable(c, env, c->self);
  if (!is_unset(this))
    return fail(c, "ReferenceError",
                "Super constructor may only be called once");
  this->get = JS_UNDEFINED;
  this->value = made;
  set_fields(c, this->set, made);
  return made;
}
static void make_private_names(Ctx *c, V env, Obj **names) {
  for (; *names && !c->failed; names++) {
    V name = string(c, (*names)->str, (*names)->len);
    Prop *p = define_key(c, env, name_key(*names));
    if (p)
      p->value = name;
  }
}
// Add to what a class makes, replacing anything that is not there to stay.
static Prop *define_member(Ctx *c, V v, Key key) {
  if (c->failed || !key.bits)
    return NULL;
  bool fixed = has_own_key(c, v, key) && !own_key(v, key);
  if (fixed && callable(v)) {
    change_function(c, v);
    fixed = false;
  }
  Prop *p = fixed ? NULL : define_key(c, v, key);
  if (p ? !p->fixed : !fixed)
    return p;
  JS_ThrowTypeError(c, "cannot redefine '%s'",
                    key_chars(key, (char[KEY_CHARS]){0}));
  return NULL;
}
// The base is on the stack. A prototype has its class below it.
static void add_member(Ctx *c, V *base, int flags, Key key, V x) {
  if (!(flags & FIELD) || flags & NAMED)
    name_closure(c, x,
                 flags & GETTER   ? "get "
                 : flags & SETTER ? "set "
                                  : "",
                 key);
  if (flags & HIDDEN && flags & FIELD) {
    add_private(c, *base, (Prop){.key = key, .value = x, .hidden = true});
    return;
  }
  Prop *p = define_member(c,
                          flags & STATIC   ? base[-1]
                          : flags & HIDDEN ? base[-1].o->self
                                           : *base,
                          key);
  if (!p)
    return;
  if (flags & (GETTER | SETTER))
    define_accessor(p, flags & SETTER, x);
  else
    *p = (Prop){.key = p->key, .value = x, .readonly = flags & HIDDEN};
  p->hidden = !(flags & FIELD);
}
// The variables behind super and, in the constructor of a subclass, this.
APART void enter_method(Ctx *c, const Code *code, V env, V self, V fn) {
  Prop *p = code->needs_home ? define_key(c, env, c->home) : NULL;
  if (p)
    p->value =
        code->role < METHOD ? own(c, fn, "prototype")->value : fn.o->self;
  p = code->role == SUBCLASS ? define_key(c, env, c->self) : NULL;
  if (p)
    *p = (Prop){.key = p->key, .value = self, .get = JS_NULL, .set = fn};
}
// Without an object to return, such a constructor gives the one super() made.
APART V leave_subclass(Ctx *c, V env, V result) {
  if (c->failed || result.tag == OBJ)
    return result;
  if (result.tag != UNDEF)
    return JS_ThrowTypeError(
        c, "Derived constructors may only return object or undefined");
  Prop *this = variable(c, env, c->self);
  check_set(c, this);
  return this->value;
}
typedef struct {
  int pc, sp;
  V env;
} Handler;

// Run an instruction that only code with classes has. Take the end of the stack
// and return the new one.
APART V *class_step(Ctx *c, const Ins *in, V env, V *top) {
  int n = in->i;
  V x;
  switch (in->op) {
  case OP_CLASS:
    top -= n;
    x = make_class(c, in->fn, env, n ? top : NULL);
    if (c->failed)
      break;
    *top++ = x;
    *top++ = own(c, x, "prototype")->value;
    break;
  case OP_INIT:
    x = closure(c, in->fn, env, JS_UNDEFINED);
    if (c->failed)
      break;
    x.o->self = top[-1];
    top[-2].o->self = x;
    break;
  case OP_PRIVATE:
    make_private_names(c, env, in->names);
    break;
  case OP_MEMBER:
    top -= 2;
    add_member(c, top - 1, n,
               n & HIDDEN ? name_key(top->o) : value_key(c, *top), top[1]);
    break;
  case OP_NAME:
    top[-3] = tostring(c, top[-3]);
    name_closure(c, top[-1], "", value_key(c, top[-3]));
    break;
  case OP_HOME:
    top[-1].o->self = top[-1 - n];
    break;
  default: // OP_SUPER
    top -= n < 0 ? 1 : n;
    x = n < 0 ? call_super(c, env, 0, NULL, top)
              : call_super(c, env, n, top, NULL);
    *top++ = x;
  }
  return top;
}
V run(Ctx *c, Code *code, V parent, V self, V fn, int argc, V *args) {
  // A nested VM may have suspended native frames with borrowed references.
  // Pin the previous generation until control returns to the caller.
  Obj *boundary = c->depth > 1 ? c->objects : NULL;
  size_t previous_threshold = c->threshold;
  if (boundary && c->rt->used + 262144 > c->threshold)
    c->threshold = c->rt->used + 262144;
  V env = parent;
  if (!code->script) {
    env = scope(c, parent);
    if (code->needs_name)
      put_key(c, env, name_key(code->name), fn);
    if (code->role != ARROW && code->needs_arguments) {
      V arguments = object(c, c->object_proto);
      for (int i = 0; i < argc && !c->failed; i++)
        put_key(c, arguments, index_key(c, i), args[i]);
      install(c, arguments, "length", num(argc));
      put(c, env, "arguments", arguments);
      if (!c->failed)
        arguments.o->kind = ARGUMENTS_OBJECT;
    }
    if (code->role == SUBCLASS || (code->needs_home && code->role != ARROW))
      enter_method(c, code, env, self, fn);
    for (int i = 0; i < code->argc; i++)
      put_key(c, env, name_key(code->params[i]),
              i < argc ? args[i] : JS_UNDEFINED);
    if (code->names)
      declare(c, env, code->names);
  } else
    declare_script(c, code);
  V local = env, result = JS_UNDEFINED;
  int pc = 0, sp = 0, hp = 0, cap = 32, hcap = 0;
  Handler *handlers = NULL;
  V *stack = mem(c, NULL, (size_t)cap * sizeof(V));
  if (!stack)
    goto done;
#define PUSH(x)                                                                \
  do {                                                                         \
    V temp_ = (x);                                                             \
    stack[sp++] = temp_;                                                       \
  } while (0)
#define POP() stack[--sp]
#define TOP stack[sp - 1]
  while (pc < code->count && tick(c)) {
    if (c->rt->used > c->threshold &&
        (code->ins[pc].op == OP_JUMP || code->ins[pc].op == OP_JT)) {
      root(fn);
      root(env);
      root(self);
      root(result);
      collect(c, boundary, stack, sp);
      JS_FreeValue(c, fn);
      JS_FreeValue(c, env);
      JS_FreeValue(c, self);
      JS_FreeValue(c, result);
    }
    if (sp + 2 > cap) {
      if (cap > 1 << 22) {
        JS_ThrowInternalError(c, "stack overflow");
        break;
      }
      cap *= 2;
      V *s = mem(c, stack, (size_t)cap * sizeof(V));
      if (!s)
        break;
      stack = s;
    }
    Ins *in = &code->ins[pc++];
    int n = in->i;
    V a, b, x;
    switch (in->op) {
    case OP_UNDEF:
      PUSH(JS_UNDEFINED);
      break;
    case OP_NULL:
      PUSH(JS_NULL);
      break;
    case OP_BOOL:
      PUSH(boolean(n));
      break;
    case OP_NUM:
      PUSH(num(in->n));
      break;
    case OP_STR:
      if (!in->literal) {
        V literal = string(c, in->s, (size_t)n);
        if (literal.tag != STR)
          break;
        in->literal = root(literal).o;
      }
      PUSH(((V){.tag = STR, .o = in->literal}));
      break;
    case OP_REGEX:
      a = str(c, in->s);
      b = str(c, in->s + strlen(in->s) + 1);
      PUSH(regex_new(c, a, b));
      break;
    case OP_FN:
      PUSH(closure(c, in->fn, env, self));
      break;
    case OP_THIS:
      PUSH(self);
      break;
    case OP_NOP:
      break;
    case OP_CLONE_SCOPE:
      a = scope(c, env.o->env);
      for (int i = 0; i < env.o->count && !c->failed; i++) {
        Prop *binding = &env.o->props[i];
        put_key(c, a, binding->key, binding->value);
      }
      env = a;
      break;
    case OP_ENTER:
      env = scope(c, env);
      declare(c, env, in->names);
      break;
    case OP_LEAVE:
      env = env.o->env;
      break;
    case OP_BODY:
      if (in->i)
        env = local = scope(c, env);
      declare(c, env, in->names);
      break;
    case OP_SWAP:
      a = POP();
      b = POP();
      PUSH(a);
      PUSH(b);
      break;
    case OP_LOAD: {
      Prop *p = variable(c, env, name_key(in->literal));
      a = JS_UNDEFINED;
      if (!p) {
        if (!n)
          fail(c, "ReferenceError", "%s is not defined", in->literal->str);
      } else if (p->get.tag == UNDEF)
        a = p->value;
      else {
        check_set(c, p);
        if (!c->failed) // only the global object can hold a real getter
          a = call(c, p->get, c->global, 0, NULL);
      }
      PUSH(a);
      break;
    }
    case OP_STORE: {
      Key key = name_key(in->literal);
      a = resolve(c, env, key);
      if (a.tag == UNDEF && (!c->compat || in->strict))
        fail(c, "ReferenceError", "%s is not defined", in->literal->str);
      else
        insist(c, in, put_key(c, a.tag == UNDEF ? c->global : a, key, TOP),
               key);
      break;
    }
    case OP_DEF:
      set_up(c, code, n >= 2 ? local : env, in, &TOP);
      break;
    case OP_OBJ:
      PUSH(object(c, c->object_proto));
      break;
    case OP_ARRAY:
      PUSH(array(c));
      break;
    case OP_GET:
    case OP_METHOD:
    case OP_DEL: {
      Key key = n == PRIVATE ? name_key(POP().o) : value_key(c, POP());
      if (!key.bits)
        break;
      a = POP();
      if (in->op == OP_METHOD)
        PUSH(a);
      if (in->op == OP_DEL && n)
        fail(c, "ReferenceError", "cannot delete a property of super");
      else if (in->op == OP_DEL) {
        int gone = del(c, a, key);
        insist(c, in, gone, key);
        PUSH(boolean(gone > 0));
      } else
        PUSH(find(c, env, n, a, key));
      break;
    }
    case OP_SET: {
      x = POP();
      Key key = n == PRIVATE ? name_key(POP().o) : value_key(c, POP());
      a = POP();
      if (key.bits)
        change(c, in, env, n, a, key, x);
      PUSH(x);
      break;
    }
    case OP_FIELD: {
      x = POP();
      Key key = value_key(c, POP());
      if (n)
        name_closure(c, x, "", key);
      define_field(c, TOP, key, x);
      break;
    }
    case OP_ACCESSOR: {
      x = POP();
      Key key = value_key(c, POP());
      name_closure(c, x, n ? "set " : "get ", key);
      Prop *p = c->failed ? NULL : define_key(c, TOP, key);
      if (p)
        define_accessor(p, n, x);
      break;
    }
    case OP_CLASS:
    case OP_INIT:
    case OP_PRIVATE:
    case OP_MEMBER:
    case OP_NAME:
    case OP_HOME:
    case OP_SUPER:
      sp = (int)(class_step(c, in, env, stack + sp) - stack);
      break;
    case OP_COPY:
      x = POP();
      copy_fields(c, TOP, x, stack + sp - 1 - (int)in->n - n, n);
      break;
    case OP_APPEND:
      if (n)
        put_key(c, TOP, c->length, num((double)TOP.o->len + 1));
      else {
        x = POP();
        add_element(c, TOP, TOP.o->len, x);
      }
      break;
    case OP_SPREAD:
      x = items(c, POP());
      if (!c->failed)
        add_items(c, TOP, x, 0);
      break;
    case OP_GATHER:
    case OP_REST: {
      V *from = in->op == OP_REST ? args + n : stack + sp - n;
      int count = in->op == OP_REST ? argc - n : n;
      a = array(c);
      for (int i = 0; i < count && !c->failed; i++)
        add_element(c, a, (size_t)i, from[i]);
      if (in->op == OP_GATHER)
        sp -= n;
      PUSH(a);
      break;
    }
    case OP_TAIL:
      a = array(c);
      if (!c->failed)
        add_items(c, a, TOP, (size_t)n);
      TOP = a;
      break;
    case OP_ARG:
      PUSH(n < argc ? args[n] : JS_UNDEFINED);
      break;
    case OP_PICK:
      PUSH(stack[sp - 1 - n]);
      break;
    case OP_PROTO:
      x = POP();
      if (x.tag == OBJ || x.tag == NIL)
        TOP.o->proto = x;
      break;
    case OP_DUP:
      PUSH(TOP);
      break;
    case OP_DUP2:
      PUSH(stack[sp - 2]);
      PUSH(stack[sp - 2]);
      break;
    case OP_POP:
      --sp;
      break;
    case OP_RESULT:
      result = POP();
      break;
    case OP_CALL:
    case OP_NEW: {
      V list = n < 0 ? POP() : JS_UNDEFINED;
      sp -= n < 0 ? 0 : n;
      V *argv = stack + sp;
      b = POP();
      if (in->op == OP_NEW) {
        if (!constructs(c, b)) {
          JS_ThrowTypeError(c, "value is not a constructor");
          break;
        }
        Prop *own_proto = own(c, b, "prototype");
        V p = own_proto && !own_proto->accessor ? own_proto->value
                                                : get(c, b, "prototype");
        a = object(c, p.tag == OBJ ? p : c->object_proto);
      } else
        a = POP();
      Caller *how = in->op == OP_NEW ? construct : call;
      x = n < 0 ? apply(c, how, b, a, list) : how(c, b, a, n, argv);
      PUSH(x);
      break;
    }
// Two numbers mean the same in both modes. Leave every other pair to binary.
#define NUMERIC(op, result)                                                    \
  case op:                                                                     \
    a = stack[sp - 2];                                                         \
    b = TOP;                                                                   \
    if (a.tag != NUM || b.tag != NUM)                                          \
      goto generic;                                                            \
    sp--;                                                                      \
    TOP = result;                                                              \
    break
      NUMERIC(OP_ADD, num(a.n + b.n));
      NUMERIC(OP_SUB, num(a.n - b.n));
      NUMERIC(OP_MUL, num(a.n * b.n));
      NUMERIC(OP_DIV, num(a.n / b.n));
      NUMERIC(OP_LT, boolean(a.n < b.n));
      NUMERIC(OP_GT, boolean(a.n > b.n));
      NUMERIC(OP_LE, boolean(a.n <= b.n));
      NUMERIC(OP_GE, boolean(a.n >= b.n));
      NUMERIC(OP_EQ, boolean(a.n == b.n));
      NUMERIC(OP_NE, boolean(a.n != b.n));
      NUMERIC(OP_SAME, boolean(a.n == b.n));
      NUMERIC(OP_NOT_SAME, boolean(a.n != b.n));
    case OP_IN:
      if (!n)
        goto generic;
      b = POP();
      a = POP();
      if (b.tag != OBJ)
        JS_ThrowTypeError(c,
                          "Cannot use 'in' operator to search for '%s' in a "
                          "value that is no object",
                          a.o->str);
      PUSH(boolean(own_key(b, name_key(a.o))));
      break;
    generic:
    case OP_MOD:
    case OP_POW:
    case OP_AND:
    case OP_OR:
    case OP_XOR:
    case OP_SHL:
    case OP_SHR:
    case OP_USHR:
    case OP_INSTANCEOF:
      b = POP();
      a = POP();
      PUSH(binary(c, in->op, a, b, in->line));
      break;
    case OP_PLUS:
    case OP_NEG:
    case OP_BITNOT:
    case OP_NOT:
    case OP_TYPEOF:
    case OP_VOID:
      TOP = unary(c, in->op, TOP, in->line);
      break;
    case OP_TEXT:
      TOP = tostring(c, TOP);
      break;
    case OP_JUMP:
      pc = n;
      break;
    case OP_JF:
      if (!truth(POP()))
        pc = n;
      break;
    case OP_JT:
      if (truth(POP()))
        pc = n;
      break;
    case OP_DEFAULT:
    case OP_NULLISH:
      if (TOP.tag == UNDEF || (TOP.tag == NIL && in->op == OP_NULLISH))
        sp--;
      else
        pc = n;
      break;
    case OP_CHAIN:
      if (TOP.tag > NIL)
        break;
      pc = n;
      if ((int)in->n & CHAIN_CALL)
        sp--;
      TOP = JS_UNDEFINED;
      if ((int)in->n & CHAIN_METHOD)
        PUSH(JS_UNDEFINED);
      break;
    case OP_TRY:
      if (hp == hcap) {
        hcap = hcap ? hcap * 2 : 4;
        Handler *h = mem(c, handlers, (size_t)hcap * sizeof *h);
        if (!h)
          goto done;
        handlers = h;
      }
      handlers[hp++] = (Handler){n, sp, env};
      break;
    case OP_ENDTRY:
      hp--;
      break;
    case OP_THROW:
      c->error = POP();
      c->fatal = JS_IsUncatchableError(c->error);
      c->failed = true;
      break;
    case OP_RETURN:
      result = POP();
      goto done;
    case OP_FIELDS:
      if (TOP.tag <= NIL)
        JS_ThrowTypeError(c, "cannot take fields from %s",
                          TOP.tag == NIL ? "null" : "undefined");
      break;
    case OP_ITEMS:
      TOP = items(c, TOP);
      break;
    case OP_KEYS:
      a = POP();
      PUSH(all_names(c, a));
      break;
    case OP_PRESENT:
      a = POP();
      if (!has_key(c, a.o->self, value_key(c, TOP))) {
        --sp;
        pc = n;
      }
      break;
    case OP_UPDATE: {
      Key key;
      int how = (int)in->n;
      if (in->literal) {
        key = name_key(in->literal);
        a = resolve(c, env, key);
        if (a.tag == UNDEF)
          fail(c, "ReferenceError", "%s is not defined", in->literal->str);
      } else {
        key = how == PRIVATE ? name_key(POP().o) : value_key(c, POP());
        a = POP();
        if (!key.bits)
          break;
      }
      b = find(c, env, how, a, key);
      if (b.tag != NUM)
        b = unary(c, OP_PLUS, b, in->line);
      if (b.tag != NUM)
        break;
      x = num(b.n + (n > 0 ? 1 : -1));
      change(c, in, env, how, a, key, x);
      PUSH(n == 2 || n == -2 ? b : x);
      break;
    }
    }
    if (c->failed) {
      if (!hp || c->fatal)
        break;
      Handler h = handlers[--hp];
      env = h.env;
      pc = h.pc;
      sp = h.sp;
      PUSH(c->error);
      c->error = JS_UNDEFINED;
      c->failed = false;
    }
  }
done:
  if (code->role == SUBCLASS)
    result = leave_subclass(c, env, result);
  if (boundary)
    c->threshold = previous_threshold;
  mem(c, stack, 0);
  mem(c, handlers, 0);
  return c->failed ? JS_EXCEPTION : result;
}
