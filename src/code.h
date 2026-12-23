#ifndef FLEA_CODE_H
#define FLEA_CODE_H
#include "internal.h"
typedef enum {
  OP_UNDEF,
  OP_NULL,
  OP_BOOL,
  OP_NUM,
  OP_STR,
  OP_REGEX,
  OP_FN,
  OP_THIS,
  OP_NOP,
  OP_ENTER, // start a scope that has the given names, all still unset
  OP_CLONE_SCOPE,
  OP_LEAVE,
  OP_BODY, // the same for a function body, once the parameters are set. It
           // shares their scope unless i.
  OP_SWAP,
  OP_LOAD,
  OP_STORE,
  OP_DEF, // LOAD i=1 allows missing name. DEF i=0 let, 1 const, 2 var in
          // function scope, 3 var if missing. STORE and DEF leave value
  OP_OBJ,
  OP_ARRAY, // push empty object or array
  OP_GET,
  OP_SET,
  OP_DEL,      // SET pops base,key,value pushes value
  OP_FIELD,    // base,key,value -> base. i=1 names a new function by its key
  OP_ACCESSOR, // base,key,function -> base. i=0 get, 1 set
  OP_COPY,     // keys...,(n others),base,value -> without value, whose fields
               // base gets, except for the i keys
  OP_PROTO,    // base,value -> base
  OP_CLASS,    // push a new class with the constructor fn, and its prototype.
               // i=1 pops what it extends first
  OP_INIT,     // class,prototype -> class,prototype. Each new object goes
               // through fn, which sets its fields
  OP_MEMBER,   // base,key,value -> base. Add to a prototype, the class below
               // it, or an object that gets a field. i=flags
  OP_PRIVATE,  // make private names, which the current scope keeps
  OP_NAME,   // key,x,class -> key,x,class. Name the class before x runs for it
  OP_HOME,   // function -> function, which finds super above the object that
             // is i below it on the stack
  OP_SUPER,  // args... -> this. Construct what the class extends. i as in NEW
  OP_APPEND, // array,value -> array. i=1 appends a hole instead of a value
  OP_SPREAD, // array,items -> array
  OP_GATHER, // i values -> array
  OP_TAIL,   // items -> array of those from i on
  OP_ARG,    // push argument i
  OP_REST,   // push an array of the arguments from i on
  OP_PICK,   // push the value i below the top
  OP_DUP,
  OP_DUP2,
  OP_POP,
  OP_RESULT, // RESULT pops script completion
  OP_METHOD, // base,key -> base,fn
  OP_CALL,
  OP_NEW, // self,fn,args... (NEW only fn,args...). i=-1 has args in an array
  // Binary operators, then unary ones, in the order of op_text.
  OP_ADD,
  OP_SUB,
  OP_MUL,
  OP_DIV,
  OP_MOD,
  OP_POW,
  OP_AND,
  OP_OR,
  OP_XOR,
  OP_SHL,
  OP_SHR,
  OP_USHR,
  OP_LT,
  OP_GT,
  OP_LE,
  OP_GE,
  OP_EQ,
  OP_NE,
  OP_SAME,
  OP_NOT_SAME,
  OP_INSTANCEOF,
  OP_IN, // i=1 has a private name on the left
  OP_PLUS,
  OP_NEG,
  OP_BITNOT,
  OP_NOT,
  OP_TYPEOF,
  OP_VOID,
  OP_TEXT, // value -> string
  OP_JUMP,
  OP_JF,
  OP_JT, // absolute i, conditional pops
  // These jump and keep the value, or drop it and go on: unless it is
  // undefined, and unless it is undefined or null.
  OP_DEFAULT,
  OP_NULLISH,
  OP_CHAIN, // jump if undefined or null, leaving undefined. n=CHAIN_ flags
  OP_TRY,
  OP_ENDTRY,
  OP_THROW,
  OP_RETURN,  // catch target i with error pushed
  OP_FIELDS,  // throw if the value is undefined or null
  OP_ITEMS,   // string -> array of its characters. Arrays stay themselves
  OP_KEYS,    // object -> array of keys
  OP_PRESENT, // key,keys -> key, or skip to i if the object lost that key
  OP_UPDATE   // i=+1,-1 prefix or +2,-2 postfix; without a name pop
              // base,key
} Op;
// The value is a function above its receiver, or both must be left undefined.
enum { CHAIN_CALL = 1, CHAIN_METHOD = 2 };
enum {
  GETTER = 1,
  SETTER = 2,
  FIELD = 4,
  NAMED = 8, // the field holds a new function, which takes the name of its key
  STATIC = 16,
  HIDDEN = 32 // the key is a private name
};
// How GET, SET, DEL and METHOD, with i, and UPDATE, with n, look for a key:
// where super does, for the base this, or as a private name.
enum { ABOVE = 1, PRIVATE = 2 };
typedef enum {
  FUNCTION,
  CLASS, // the constructor of one, which only new can call
  SUBCLASS,
  METHOD, // cannot be called by new, like those that follow
  BLOCK,  // of static statements in a class
  ARROW
} Role;
typedef struct {
  Op op;
  int line;
  Obj *literal; // rooted
  int i;
  bool strict; // from the text of a class, where JavaScript is strict
  union {
    double n;
    char *s;
    Code *fn;
    Obj **names; // of ENTER, BODY and PRIVATE, up to a NULL. Others hold them
  };
} Ins; // STR s, i=length or literal, REGEX s=pattern\0flags\0, BOOL i=value,
       // CALL/NEW i=argc, LOAD/STORE/DEF/UPDATE literal=variable name
struct Code {
  Code *next, *owner;
  size_t refs;
  bool needs_arguments, needs_name, needs_home;
  Ins *ins;
  int count, cap;
  Obj *name, **params; // rooted
  Obj **names;         // that are unset at first, as in Ins
  Obj **vars;          // of a script: names that let must not have taken
  int argc, arity;     // params to bind on entry, and those a caller must give
  Role role;
  bool script, split; // has an OP_BODY
  bool strict;        // from the text of a class, like its instructions
  const char *source; // text of the function, kept in the strings of its owner
  int length;
  void *strings;
};
extern const char *const op_text[]; // source text of OP_ADD to OP_VOID
V unary(Ctx *, Op, V, int);
V binary(Ctx *, Op, V, V, int);
#endif
