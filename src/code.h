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
  OP_DEL, // SET pops base,key,value pushes value
  OP_DUP,
  OP_DUP2,
  OP_POP,
  OP_RESULT, // RESULT pops script completion
  OP_METHOD, // base,key -> base,fn
  OP_CALL,
  OP_NEW, // self,fn,args... (NEW only fn,args...)
  OP_BINARY,
  OP_UNARY, // operator in s
  OP_JUMP,
  OP_JF,
  OP_JT, // absolute i, conditional pops
  OP_TRY,
  OP_ENDTRY,
  OP_THROW,
  OP_RETURN, // catch target i with error pushed
  OP_REQUIRE_ARRAY,
  OP_KEYS,  // object -> array of keys
  OP_UPDATE // i=+1,-1 prefix or +2,-2 postfix; if s NULL pop base,key else
            // variable s
} Op;
typedef struct {
  Op op;
  int line;
  Obj *literal;
  int i;
  union {
    double n;
    char *s;
    Code *fn;
  };
} Ins; // STR i=length, REGEX s=pattern\0flags\0, BOOL i=value, CALL/NEW i=argc
struct Code {
  Code *next, *owner;
  size_t refs;
  bool needs_arguments, needs_name;
  Ins *ins;
  int count, cap;
  char *name, **params;
  int argc;
  bool arrow, script;
  void *strings;
};
#endif
