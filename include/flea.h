#ifndef FLEA_H
#define FLEA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct JSContext JSContext;
typedef struct JSRuntime JSRuntime;
typedef struct Obj Obj;
typedef enum { UNDEF, NIL, BOOL, NUM, STR, OBJ, EXC } Tag;
typedef struct {
  Tag tag;
  union {
    double n;
    Obj *o;
  };
} JSValue;
typedef JSValue JSValueConst;
typedef JSValue (*Native)(JSContext *, JSValue, int, JSValue *);
#define JS_UNDEFINED ((JSValue){0})
#define JS_NULL ((JSValue){.tag = NIL})
#define JS_EXCEPTION ((JSValue){.tag = EXC})
#define JS_IsException(v) ((v).tag == EXC)
#define JS_IsBool(v) ((v).tag == BOOL)
#define JS_IsString(v) ((v).tag == STR)
#define JS_IsNumber(v) ((v).tag == NUM)
#define JS_IsNull(v) ((v).tag == NIL)
#define JS_IsUndefined(v) ((v).tag == UNDEF)
#define JS_EVAL_TYPE_GLOBAL 0
JSRuntime *JS_NewRuntime(void);
void JS_FreeRuntime(JSRuntime *);
JSContext *JS_NewContext(JSRuntime *);
void JS_FreeContext(JSContext *);
void flea_gc(JSContext *);
typedef enum { FLEA_STRICT, FLEA_COMPAT } FleaMode;
JSContext *flea_new_context(JSRuntime *, FleaMode);
JSValue JS_Eval(JSContext *, const char *, size_t, const char *, int);
JSValue JS_Call(JSContext *, JSValue, JSValue, int, JSValue *);
JSValue JS_NewArray(JSContext *);
JSValue JS_NewString(JSContext *, const char *);
JSValue JS_NewCFunction(JSContext *, Native, const char *, int);
JSValue JS_GetGlobalObject(JSContext *);
JSValue JS_GetPropertyStr(JSContext *, JSValue, const char *);
int JS_SetPropertyStr(JSContext *, JSValue, const char *, JSValue);
int JS_SetPropertyUint32(JSContext *, JSValue, uint32_t, JSValue);
JSValue JS_NewInt32(JSContext *, int32_t);
JSValue JS_NewInt64(JSContext *, int64_t);
const char *JS_ToCString(JSContext *, JSValue);
const char *JS_ToCStringLen(JSContext *, size_t *, JSValue);
void JS_FreeCString(JSContext *, const char *);
int JS_ToBool(JSContext *, JSValue);
int JS_ToFloat64(JSContext *, double *, JSValue);
int JS_ToInt64(JSContext *, int64_t *, JSValue);
// Native arguments are borrowed. Return an owned value, using JS_DupValue
// to return a borrowed argument. Property setters consume their value.
JSValue JS_DupValue(JSContext *, JSValue);
void JS_FreeValue(JSContext *, JSValue);
JSValue JS_GetException(JSContext *);
JSValue JS_Throw(JSContext *, JSValue);
JSValue JS_ThrowTypeError(JSContext *, const char *, ...);
JSValue JS_ThrowInternalError(JSContext *, const char *, ...);
JSValue JS_ThrowPlainError(JSContext *, const char *, ...);
JSValue JS_ThrowOutOfMemory(JSContext *);
JSValue JS_ParseJSON(JSContext *, const char *, size_t, const char *);
JSValue JS_JSONStringify(JSContext *, JSValue, JSValue, JSValue);
void JS_SetMemoryLimit(JSRuntime *, size_t);
void JS_SetMaxStackSize(JSRuntime *, size_t);
void JS_SetInterruptHandler(JSRuntime *, int (*)(JSRuntime *, void *), void *);
void JS_SetContextOpaque(JSContext *, void *);
void *JS_GetContextOpaque(JSContext *);
void JS_UpdateStackTop(JSRuntime *);
bool JS_IsUncatchableError(JSValue);
void JS_SetUncatchableError(JSContext *, JSValue);
typedef struct {
  int64_t malloc_size, memory_used_size;
} JSMemoryUsage;
void JS_ComputeMemoryUsage(JSRuntime *, JSMemoryUsage *);
#endif
