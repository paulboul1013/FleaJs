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
  OP_ENTER,
  OP_CLONE_SCOPE,
  OP_LEAVE,
  OP_SWAP,
  OP_LOAD,
  OP_STORE,
  OP_DEF, // LOAD i=1 allows missing name. DEF i=0 let, 1 const, 2 var in
          // function scope, 3 var if missing. STORE and DEF leave value
  OP_OBJ,
  OP_ARRAY, // push empty object or array
  OP_GET,
  OP_SET,
  OP_DEL,   // SET pops base,key,value pushes value
  OP_FIELD, // base,key,value -> base. i=1 names a new function by its key
  OP_PROTO, // base,value -> base
  OP_DUP,
  OP_DUP2,
  OP_POP,
  OP_RESULT, // RESULT pops script completion
  OP_METHOD, // base,key -> base,fn
  OP_CALL,
  OP_NEW, // self,fn,args... (NEW only fn,args...)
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
  OP_IN,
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
  OP_ITEMS,   // string -> array of its characters. Arrays stay themselves
  OP_KEYS,    // object -> array of keys
  OP_PRESENT, // key,keys -> key, or skip to i if the object lost that key
  OP_UPDATE   // i=+1,-1 prefix or +2,-2 postfix; without a name pop
              // base,key
} Op;
// The value is a function above its receiver, or both must be left undefined.
enum { CHAIN_CALL = 1, CHAIN_METHOD = 2 };
typedef struct {
  Op op;
  int line;
  Obj *literal; // rooted
  int i;
  union {
    double n;
    char *s;
    Code *fn;
  };
} Ins; // STR s, i=length or literal, REGEX s=pattern\0flags\0, BOOL i=value,
       // CALL/NEW i=argc, LOAD/STORE/DEF/UPDATE literal=variable name
struct Code {
  Code *next, *owner;
  size_t refs;
  bool needs_arguments, needs_name;
  Ins *ins;
  int count, cap;
  Obj *name, **params; // rooted
  int argc;
  bool arrow, script, method;
  const char *source; // text of the function, kept in the strings of its owner
  int length;
  void *strings;
};
extern const char *const op_text[]; // source text of OP_ADD to OP_VOID
V unary(Ctx *, Op, V, int);
V binary(Ctx *, Op, V, V, int);
#endif
