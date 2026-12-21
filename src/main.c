#include "flea.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  int i = 1;
  bool compat = i < argc && !strcmp(argv[i], "--compat");
  if (compat)
    i++;
  bool eval = i < argc && !strcmp(argv[i], "-e");
  if (eval)
    i++;
  if (argc != i + 1) {
    fprintf(stderr, "usage: fleajs [--compat] [-e source | file]\n");
    return 2;
  }
  char *s = argv[i];
  size_t len = strlen(s);
  if (!eval) {
    FILE *f = fopen(s, "rb");
    if (!f) {
      perror(s);
      return 2;
    }
    if (fseek(f, 0, SEEK_END) || ftell(f) < 0) {
      fclose(f);
      return 2;
    }
    len = (size_t)ftell(f);
    rewind(f);
    s = malloc(len + 1);
    if (!s || fread(s, 1, len, f) != len) {
      free(s);
      fclose(f);
      return 2;
    }
    s[len] = 0;
    fclose(f);
  }
  JSRuntime *rt = JS_NewRuntime();
  JSContext *c = flea_new_context(rt, compat ? FLEA_COMPAT : FLEA_STRICT);
  if (!c) {
    JS_FreeRuntime(rt);
    if (!eval)
      free(s);
    return 2;
  }

  JSValue v = JS_Eval(c, s, len, eval ? "<eval>" : argv[i], 0);
  bool bad = JS_IsException(v);
  if (bad)
    v = JS_GetException(c);
  if (bad || eval) {
    const char *text = JS_ToCString(c, v);
    fprintf(bad ? stderr : stdout, "%s\n", text ? text : "unprintable value");
    JS_FreeCString(c, text);
  }
  JS_FreeValue(c, v);
  JS_FreeContext(c);
  JS_FreeRuntime(rt);
  if (!eval)
    free(s);
  return bad ? 1 : 0;
}
