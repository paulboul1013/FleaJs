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
// Bytes still held after a script ran and everything unused was collected.
static long long growth(JSRuntime *rt, JSContext *c, const char *script) {
  JSMemoryUsage before, after;
  flea_gc(c);
  JS_ComputeMemoryUsage(rt, &before);
  JS_FreeValue(c, eval(c, script));
  // The script's own code goes one collection after its last closure.
  flea_gc(c);
  flea_gc(c);
  JS_ComputeMemoryUsage(rt, &after);
  return (long long)(after.malloc_size - before.malloc_size);
}
// Wherever memory runs out, everything goes back in the end.
static int starved(const char *script) {
  int failed = 0, runs = 0;
  for (size_t spare = 64; spare < 50000; spare += spare / 40 + 16, runs++) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *c = flea_new_context(rt, FLEA_STRICT);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt, &usage);
    JS_SetMemoryLimit(rt, (size_t)usage.malloc_size + spare);
    JSValue v = eval(c, script);
    failed += JS_IsException(v);
    JS_FreeValue(c, JS_IsException(v) ? JS_GetException(c) : v);
    JS_FreeContext(c);
    JS_ComputeMemoryUsage(rt, &usage);
    CHECK(usage.malloc_size == 0);
    JS_FreeRuntime(rt);
  }
  CHECK(failed > 0 && failed < runs);
  printf("out of memory in %d of %d runs\n", failed, runs);
  return 0;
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
  // Objects share each name, so its length is paid for once, not per object.
  JS_FreeValue(c, eval(c, "var kept = null;"));
  const char *few = "kept = []; for (var i=0; i<1000; i++) kept[i] = {k: i};",
             *many =
                 "kept = []; for (var i=0; i<1000; i++)"
                 "  kept[i] = {a_property_name_of_forty_characters_long: i};";
  long long small = growth(rt, c, few);
  JS_FreeValue(c, eval(c, "kept = null;"));
  long long large = growth(rt, c, many);
  JS_FreeValue(c, eval(c, "kept = null;"));
  CHECK(small > 0 && large - small < 1000);
  // Array indices are not names: their digits cost nothing.
  small = growth(rt, c, "kept = {}; for (var i=0; i<1000; i++) kept[i] = i;");
  JS_FreeValue(c, eval(c, "kept = null;"));
  large = growth(rt, c,
                 "kept = {}; for (var i=0; i<1000; i++)"
                 "  kept[4000000000 + i] = i;");
  JS_FreeValue(c, eval(c, "kept = null;"));
  CHECK(small > 0 && large == small);
  // A name goes away with its last user, along with the room made for it.
  CHECK(growth(rt, c,
               "(function(){ var o = {};"
               "for (var i=0; i<20000; i++) o['name' + String(i)] = i;"
               "for (var k in o) if (o[k] !== Number(k.slice(4)))"
               "  throw new Error(k); })()") == 0);
  // The host and scripts reach one property by the same text.
  JSValue shared = eval(c, "kept = {type: 'click', 7: 'seven'}; kept");
  JSValue seen = JS_GetPropertyStr(c, shared, "type");
  CHECK(JS_IsString(seen));
  JS_FreeValue(c, seen);
  seen = JS_GetPropertyStr(c, shared, "7");
  CHECK(JS_IsString(seen));
  JS_FreeValue(c, seen);
  CHECK(JS_IsUndefined(JS_GetPropertyStr(c, shared, "never_mentioned")));
  CHECK(JS_SetPropertyStr(c, shared, "8", JS_NewInt32(c, 80)) >= 0);
  CHECK(JS_SetPropertyUint32(c, shared, 9, JS_NewInt32(c, 90)) >= 0);
  CHECK(JS_SetPropertyStr(c, shared, "a\xc0\x80z", JS_NewInt32(c, 100)) >= 0);
  JS_FreeValue(c, shared);
  CHECK(eval(c, "kept[8] + kept['9'] + kept['a\\0z']").n == 270);
  JS_FreeValue(c, eval(c, "kept = null;"));
  // Getters may collect while the host's own stringify call is still walking
  // the keys they deleted and the objects they returned.
#define CHURN "for (var i=0; i<20000; i++) ({i: i});"
  v = eval(c, "(function(){ var o = {};"
              "function slow(){ " CHURN " return 1; }"
              "Object.defineProperty(o, 'first', {enumerable: true,"
              "  get: function(){ delete o['gone' + String(1)]; " CHURN
              "    var made = {inner: {}}; made['y' + String(1)] = 2;"
              "    Object.defineProperty(made.inner, 'x',"
              "      {enumerable: true, get: slow});"
              "    return made; }});"
              "o['gone' + String(1)] = 1; o.last = 3; return o; })()");
  CHECK(!JS_IsException(v));
  JSValue json = JS_JSONStringify(c, v, JS_UNDEFINED, JS_UNDEFINED);
  message = JS_ToCString(c, json);
  CHECK(message &&
        !strcmp(message,
                "{\"first\":{\"inner\":{\"x\":1},\"y1\":2},\"last\":3}"));
  JS_FreeCString(c, message);
  JS_FreeValue(c, json);
  JS_FreeValue(c, v);
  // So may toJSON and the replacer, which the host can also pass.
  v = eval(c, "(function(){ var o = {list: [1, {toJSON: function(key){"
              "  " CHURN " return ['json' + key]; }}], drop: 1};"
              "return [o, function(key, value){ " CHURN
              "  return key === 'drop' ? undefined"
              "    : typeof value === 'number' ? [value + 1] : value; }]; })()");
  JSValue subject = JS_GetPropertyStr(c, v, "0"),
          replacer = JS_GetPropertyStr(c, v, "1");
  JS_FreeValue(c, v);
  json = JS_JSONStringify(c, subject, replacer, JS_NewInt32(c, 1));
  message = JS_ToCString(c, json);
  CHECK(!message && JS_IsException(json));
  JS_FreeValue(c, JS_GetException(c)); // numbers turn into lists without end
  replacer = JS_NewArray(c);
  CHECK(JS_SetPropertyUint32(c, replacer, 0, JS_NewString(c, "list")) >= 0);
  json = JS_JSONStringify(c, subject, replacer, JS_NewInt32(c, 1));
  message = JS_ToCString(c, json);
  CHECK(message && !strcmp(message, "{\n \"list\": [\n  1,\n  [\n"
                                    "   \"json1\"\n  ]\n ]\n}"));
  JS_FreeCString(c, message);
  JS_FreeValue(c, json);
  JS_FreeValue(c, subject);
  JS_FreeValue(c, replacer);
  // A large live heap must not turn every host call into a full collection.
  JS_FreeValue(c, eval(c, "var big = [];"
                          "for (var i=0; i<30000; i++) big[i] = {v: i};"));
  JSValue idle = eval(c, "(function(){})");
  JSValue churn = eval(c, "(function(){ var o = {a: [1,2,3]}; return 1; })");
  flea_gc(c);
  JS_ComputeMemoryUsage(rt, &start);
  CHECK(start.malloc_size > 8 * 1024 * 1024);
  JS_FreeValue(c, JS_Call(c, churn, JS_UNDEFINED, 0, NULL));
  JS_ComputeMemoryUsage(rt, &end);
  CHECK(end.malloc_size > start.malloc_size);
  JS_FreeValue(c, JS_Call(c, idle, JS_UNDEFINED, 0, NULL));
  JSMemoryUsage after;
  JS_ComputeMemoryUsage(rt, &after);
  CHECK(after.malloc_size >= end.malloc_size);
  // Garbage must still be reclaimed before it exhausts a tight limit.
  JS_SetMemoryLimit(rt, (size_t)start.malloc_size + 1024 * 1024);
  for (int i = 0; i < 2000; i++)
    CHECK(!JS_IsException(JS_Call(c, churn, JS_UNDEFINED, 0, NULL)));
  // Temporaries live during a collection inside one call must not count as live
  // heap for the next, whose nested runs cannot reclaim them.
  JSValue fill = eval(c, "(function(n){ var t = [];"
                         "for (var i=0; i<n; i++) t[i] = {v: i}; })");
  JSValue nest = eval(c, "(function(f, n){ [n].forEach(f); })");
  JS_SetMemoryLimit(rt, (size_t)start.malloc_size * 5 / 2);
  for (int n = 20000; n <= 30000; n += 5000) {
    JSValue size = JS_NewInt32(c, n), args[] = {fill, JS_NewInt32(c, 30000)};
    CHECK(!JS_IsException(JS_Call(c, fill, JS_UNDEFINED, 1, &size)));
    CHECK(!JS_IsException(JS_Call(c, nest, JS_UNDEFINED, 2, args)));
  }
  JS_FreeValue(c, fill);
  JS_FreeValue(c, nest);
  JS_SetMemoryLimit(rt, 0);
  JS_FreeValue(c, idle);
  JS_FreeValue(c, churn);
  JS_FreeValue(c, eval(c, "big = null;"));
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
  // Programs that stop short, some while the compiler is only looking ahead.
  const char *unfinished[] = {
      "function incomplete(",
      "[function",
      "({a: function f",
      "`${[function",
      "[...",
      "({a: [",
      "(a, [b",
      "for (let [",
      "try {",
      "switch (1) { case",
      "({get x() {}, ",
      "a: for (;;) { `${",
  };
  for (size_t i = 0; i < sizeof unfinished / sizeof *unfinished; i++) {
    CHECK(JS_IsException(eval(c, unfinished[i])));
    JS_FreeValue(c, JS_GetException(c));
  }
  // So are classes that cannot be, before anything runs.
  JS_FreeValue(c, eval(c, "var ran = false;"));
  const char *wrong[] = {
      "class { }",
      "class A { constructor() {} constructor() {} }",
      "class A { 'constructor'() {} constructor() {} }",
      "class A { get constructor() {} }",
      "class A { get x(a) {} }",
      "class A { set x() {} }",
      "class A { m() {}, n() {} }",
      "class A { m",
      "class A {} class A {}",
      "() => {} || 1",
      "let f = () => {} + 1",
      "class A { m(a, a) {} }",
      "class A { m() { { function f() {} function f() {} } } }",
      "class A { constructor() { super(); } }",
      "class A extends Object { m() { super(); } }",
      "class A extends Object { constructor() { ({m() { super(); }}); } }",
      "class A { m() { super; } }",
      "class A extends { }",
      "class A { a b }",
      "class A { a = 1, b }",
      "class A { constructor = 1 }",
      "class A { a = arguments }",
      "class A extends Object { a = () => super() }",
      "class A { static prototype() {} }",
      "class A { static constructor = 1 }",
      "class A { static { return; } }",
      "class A { static { arguments; } }",
      "for (;;) { class A { static { break; } } }",
      "class A { m() { this.#a; } }",
      "class A { #a; } new A().#a;",
      "class A { #a; #a() {} }",
      "class A { get #a() {} static set #a(v) {} }",
      "class A { #a; m() { delete this.#a; } }",
      "class A { #a; m() { return 1 + #a in this; } }",
      "class A { m() { class B { #a; } this.#a; } }",
      "class A extends (o => o.#a, Object) { #a; }",
      "if (1) class A {}",
      "while (0) class A {}",
      "a: class A {}",
      "class A { m() { if (1) function f() {} } }",
      "({#a: 1});",
      "({a: () => super.x});",
      "({a: function() { super.x; }});",
  };
  for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
    char program[128];
    snprintf(program, sizeof program, "ran = true; %s", wrong[i]);
    CHECK(JS_IsException(eval(c, program)));
    err = JS_GetException(c);
    message = JS_ToCString(c, err);
    CHECK(message && strstr(message, "SyntaxError"));
    JS_FreeCString(c, message);
    JS_FreeValue(c, err);
  }
  v = eval(c, "ran === false");
  CHECK(JS_IsBool(v) && JS_ToBool(c, v));
  // Names declared twice are found just as early.
  const char *twice[] = {
      "let a; let a;",
      "const a = 1; let a;",
      "let a; var a;",
      "var a; let a;",
      "let a; function a() {}",
      "{ let a; { var a; } }",
      "{ { var a; } let a; }",
      "{ function a() {} let a; }",
      "{ var a; function a() {} }",
      "let {a, b: [a]} = {};",
      "for (let i, i; ; ) ;",
      "for (let i of []) { var i; }",
      "switch (1) { case 1: let a; case 2: let a; }",
      "function f(a) { let a; }",
      "function f({a}) { const a = 1; }",
      "(a) => { let a; };",
      "try { } catch (e) { let e; }",
      "try { } catch ([e]) { var e; }",
      "try { } catch ([e]) { let e; }",
      "let undefined;",
      "function f(a, a) { }",
      "(a, a) => 1;",
      "function f(a, [a]) { }",
      "({m(a, a) { }});",
  };
  for (size_t i = 0; i < sizeof twice / sizeof *twice; i++) {
    char program[128];
    snprintf(program, sizeof program, "ran = true; %s", twice[i]);
    CHECK(JS_IsException(eval(c, program)));
    err = JS_GetException(c);
    message = JS_ToCString(c, err);
    CHECK(message && strstr(message, "SyntaxError"));
    CHECK(strstr(message, "already been declared"));
    JS_FreeCString(c, message);
    JS_FreeValue(c, err);
  }
  // So are those of an earlier script, which stay as they were.
  JS_FreeValue(c, eval(c, "let once = 1; const fixed = 2;"));
  const char *again[] = {"ran = true; let once = 3;",
                         "ran = true; const once = 3;",
                         "ran = true; let fixed = 3;", "ran = true; var once;",
                         "ran = true; function fixed() {}"};
  for (size_t i = 0; i < sizeof again / sizeof *again; i++) {
    CHECK(JS_IsException(eval(c, again[i])));
    err = JS_GetException(c);
    message = JS_ToCString(c, err);
    CHECK(message && strstr(message, "SyntaxError"));
    JS_FreeCString(c, message);
    JS_FreeValue(c, err);
  }
  v = eval(c, "ran === false && once === 1 && fixed === 2");
  CHECK(JS_IsBool(v) && JS_ToBool(c, v));
  // Until its declaration runs, a name is no property of the global object. One
  // that is there keeps its value.
  JS_FreeValue(c, eval(c, "globalThis.app = 7;"));
  v = eval(c, "let had = 'late' in globalThis; let late = 1;"
              "const app = globalThis.app || 8; !had && app === 7");
  CHECK(JS_IsBool(v) && JS_ToBool(c, v));
  // It takes over even if the script itself has fixed that property by then.
  v = eval(c, "Object.defineProperty(globalThis, 'pin', {value: 1});"
              "Object.defineProperty(globalThis, 'made', {get() { return 1; },"
              "set() { throw 'called'; }}); let was = globalThis.pin;"
              "let pin = 2; const made = 3; pin++;"
              "was === 1 && pin === 3 && made === 3");
  CHECK(JS_IsBool(v) && JS_ToBool(c, v));
  // If that never happens, nothing can use the name or declare it again.
  CHECK(JS_IsException(eval(c, "let never = missing;")));
  JS_FreeValue(c, JS_GetException(c));
  const char *unusable[] = {"never;", "never = 1;", "let never = 1;"};
  for (size_t i = 0; i < sizeof unusable / sizeof *unusable; i++) {
    CHECK(JS_IsException(eval(c, unusable[i])));
    JS_FreeValue(c, JS_GetException(c));
  }
  v = eval(c, "1+2");
  CHECK(JS_IsNumber(v) && v.n == 3);
  CHECK(!starved("class A { #a = [1]; static n = 1; static { this.m = 2; }"
                 "  get a() { return this.#a; } #b() { return 3; } }"
                 "class B extends A { x = super.a; ['y'] = () => this.x; }"
                 "[1, 2].map(() => new (class extends B {})().y()[0]);"));
  JS_FreeContext(c);
  JS_ComputeMemoryUsage(rt, &end);
  CHECK(end.malloc_size == 0);
  JS_FreeRuntime(rt);
  return 0;
}
