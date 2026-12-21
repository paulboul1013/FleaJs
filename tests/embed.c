#include "flea.h"
#include <stdio.h>
#include <string.h>

#define CHECK(test)                                                            \
  do {                                                                         \
    if (!(test)) {                                                             \
      fprintf(stderr, "failed line %d: %s\n", __LINE__, #test);                \
      return 1;                                                                \
    }                                                                          \
  } while (0)

static JSValue eval(JSContext *c, const char *s) {
  return JS_Eval(c, s, strlen(s), "embedded.js", JS_EVAL_TYPE_GLOBAL);
}
static JSValue echo(JSContext *c, JSValue self, int argc, JSValue *args) {
  (void)self;
  return argc ? JS_DupValue(c, args[0]) : JS_UNDEFINED;
}
static int cancel(JSRuntime *rt, void *opaque) {
  (void)rt;
  int *calls = opaque;
  return ++*calls > 4;
}
int main(void) {
  JSRuntime *rt = JS_NewRuntime();
  CHECK(rt);
  JSContext *c = JS_NewContext(rt);
  CHECK(c);
  JSValue typed = eval(c, "let count: number = 40; count += 2; count");
  CHECK(JS_IsNumber(typed) && typed.n == 42);
  CHECK(JS_IsException(eval(c, "count = 0; let bad: number = 'oops';")));
  JSValue err = JS_GetException(c);
  const char *message = JS_ToCString(c, err);
  CHECK(message && strstr(message, "TypeError") &&
        strstr(message, "expected number"));
  JS_FreeCString(c, message);
  JS_FreeValue(c, err);
  CHECK(eval(c, "count").n == 42);
  typed = eval(c, "function add(x: number, y: number): number { return x+y; }"
                  "const twice = (x: number): number => add(x, x); twice(21)");
  CHECK(JS_IsNumber(typed) && typed.n == 42);
  const char *invalid[] = {
      "const msg = 'hello'; let size: number = msg;",
      "let x: number = 0; x = 'str';",
      "function f(x: string): number { return x; }",
      "const f = (x: number): boolean => x + 1;",
      "function f(x: number) {} f(false);",
      "const f = (x: string) => x; f(1);",
      "function f(): number {return 1;} let x: string = f();",
      "function f(x: number) {} f();",
      "function f(x: number) {} f(1, 2);",
      "function f(): number {}",
      "let x: number = 0; function f() { x = true; }",
      "function f(): string {return;}",
      "let x: boolean = false; {let x = 1;} x = 2;",
  };
  for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
    CHECK(JS_IsException(eval(c, invalid[i])));
    err = JS_GetException(c);
    message = JS_ToCString(c, err);
    CHECK(message && strstr(message, "TypeError"));
    JS_FreeCString(c, message);
    JS_FreeValue(c, err);
  }
  JSValue global = JS_GetGlobalObject(c);
  CHECK(JS_SetPropertyStr(c, global, "echo",
                          JS_NewCFunction(c, echo, "echo", 1)) >= 0);
  JSValue stop = JS_NewArray(c);
  JS_SetUncatchableError(c, stop);
  CHECK(JS_SetPropertyStr(c, global, "stop", stop) >= 0);
  JS_FreeValue(c, global);
  flea_gc(c);
  CHECK(JS_IsException(eval(c, "try { throw stop; } catch (e) { 42; }")));
  JS_FreeValue(c, JS_GetException(c));
  JSValue fn = eval(c, "(function(x){return () => echo(++x);})(40)");
  CHECK(!JS_IsException(fn));
  flea_gc(c);
  JSValue v = JS_Call(c, fn, JS_UNDEFINED, 0, NULL);
  CHECK(JS_IsNumber(v) && v.n == 41);
  JSMemoryUsage start, end;
  flea_gc(c);
  JS_ComputeMemoryUsage(rt, &start);
  for (int i = 0; i < 1000; i++) {
    v = eval(c, "(function(){let x={}; x.self=x; return 'abc';})()");
    CHECK(JS_IsString(v));
    JS_FreeValue(c, v);
    flea_gc(c);
  }
  flea_gc(c);
  JS_ComputeMemoryUsage(rt, &end);
  CHECK(end.malloc_size == start.malloc_size);
  printf("1000 eval/GC cycles: %lld -> %lld bytes\n",
         (long long)start.malloc_size, (long long)end.malloc_size);
  v = JS_Call(c, fn, JS_UNDEFINED, 0, NULL);
  CHECK(JS_IsNumber(v) && v.n == 42);
  JS_FreeValue(c, fn);
  int calls = 0;
  JS_SetInterruptHandler(rt, cancel, &calls);
  CHECK(JS_IsException(eval(c, "try {while(true){}}catch(e){42}")));
  JSValue e = JS_GetException(c);
  CHECK(JS_IsUncatchableError(e));
  JS_FreeValue(c, e);
  JS_SetInterruptHandler(rt, NULL, NULL);
  JS_SetMemoryLimit(rt, 1);
  CHECK(JS_IsException(eval(c, "1+2")));
  JS_FreeValue(c, JS_GetException(c));
  JS_SetMemoryLimit(rt, 0);
  CHECK(JS_IsException(eval(c, "function incomplete(")));
  JS_FreeValue(c, JS_GetException(c));
  v = eval(c, "1+2");
  CHECK(JS_IsNumber(v) && v.n == 3);
  JS_FreeContext(c);
  JS_ComputeMemoryUsage(rt, &end);
  CHECK(end.malloc_size == 0);
  JS_FreeRuntime(rt);
  return 0;
}
