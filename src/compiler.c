#include "code.h"
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Text {
  struct Text *next;
  char data[];
} Text;
enum { NESTING = 192 };
// A statement that break or continue can name, or leave without a name.
typedef struct Loop {
  struct Loop *outer;
  enum { LOOP, SWITCH, LABEL } kind;
  Obj *label;   // of a LABEL
  bool repeats; // the statement with that label is a loop
  int depth, breaks, continues, scope, tries;
} Loop;
// Ways to leave a try statement. A break takes LEAVE_LOOP plus twice the depth
// of what it leaves, a continue one more.
enum { LEAVE_NORMALLY, LEAVE_THROWING, LEAVE_RETURNING, LEAVE_LOOP };
typedef struct Finally {
  struct Finally *outer;
  Loop *loop;
  int entries, scope, tries;
  bool ways[LEAVE_LOOP + 2 * NESTING + 2];
} Finally;
typedef enum { END, ID, NUMBER, STRING, PUNCT } Kind;
typedef struct {
  const char *start, *next, *previous; // end of the token before
  int line;
  Kind kind;
  bool newline;
  int previous_line;
} Token;
typedef enum {
  TY_ANY,
  TY_NUMBER,
  TY_STRING,
  TY_BOOLEAN,
  TY_OBJECT,
  TY_NULL,
  TY_UNDEFINED,
  TY_FUNCTION
} Type;
typedef struct {
  struct Symbol *params;
  Type result;
  bool typed;
} Signature;
typedef struct Symbol {
  struct Symbol *prev, *allocated;
  Obj *name;
  Type type, inferred;
  Signature signature;
  struct Symbol *next_param;
  int scope;
  Code *owner;
} Symbol;
typedef struct {
  Ctx *c;
  Code *root, *code;
  const char *file;
  Token t;
  jmp_buf *fail;
  bool guessing; // errors only mean that the guess was wrong
  int depth, scope, tries, hoist, functions;
  bool discard; // statement values, as in a finally block
  Loop *loop;
  Finally *finally;
  Symbol *symbols, *allocated;
  Type value;
  Signature callee, current;
  bool returned;
  int conditional;
} Parser;

// Code keeps its strings and names alive through roots. Nothing is collected
// while compiling, so the parser itself can hold names without them.
static Obj *hold(Obj *name) { return root((V){.tag = STR, .o = name}).o; }
static void release(Ctx *c, Obj *name) {
  if (name)
    JS_FreeValue(c, (V){.tag = STR, .o = name});
}
void free_code(Ctx *c, Code *f) {
  if (!f)
    return;
  release(c, f->name);
  for (int i = 0; i < f->argc; i++)
    release(c, f->params[i]);
  for (int i = 0; i < f->count; i++) {
    release(c, f->ins[i].literal);
    if (f->ins[i].op == OP_FN)
      free_code(c, f->ins[i].fn);
  }
  for (Text *t = f->strings, *next; t; t = next) {
    next = t->next;
    mem(c, t, 0);
  }
  mem(c, f->params, 0);
  mem(c, f->ins, 0);
  mem(c, f, 0);
}
static _Noreturn void error(Parser *p, const char *msg) {
  if (!p->guessing)
    fail(p->c, "SyntaxError", "%s:%d: %s", p->file, p->t.line, msg);
  longjmp(*p->fail, 1);
}
static void *resize(Parser *p, void *old, size_t n) {
  void *q = mem(p->c, old, n);
  if (!q)
    longjmp(*p->fail, 1);
  return q;
}
// The script owns text shared with nested functions, including on parse
// failure.
static char *copy(Parser *p, const char *s, size_t n) {
  Text *t = resize(p, NULL, sizeof(*t) + n + 1);
  t->next = p->root->strings;
  p->root->strings = t;
  if (s)
    memcpy(t->data, s, n);
  t->data[n] = 0;
  return t->data;
}
static void enter(Parser *p) {
  if (++p->depth > NESTING)
    error(p, "nesting limit");
}
// Read a number and move past it. Its digits may be grouped, as in 1_000.
static double number(Parser *p, const char **s) {
  const char *start = *s;
  if (*start == '0' && (isdigit((unsigned char)start[1]) || start[1] == '_'))
    error(p, "number starts with zero");
  double x = scan_number(s);
  if (**s == '_') {
    // Scan it again without the separators, then find where that ended.
    bool prefixed = *start == '0' && isalpha((unsigned char)start[1]);
    bool hex = prefixed && (start[1] == 'x' || start[1] == 'X');
    size_t n = 0, len = 0;
    while (isalnum((unsigned char)start[n]) || strchr("_.", start[n]) ||
           (!prefixed && strchr("+-", start[n]) && (start[n - 1] | 32) == 'e'))
      if (!start[n++])
        break;
    char *text = resize(p, NULL, n + 1);
    for (size_t i = 0; i < n; i++)
      if (start[i] != '_')
        text[len++] = start[i];
    text[len] = 0;
    const char *end = text;
    x = scan_number(&end);
    len = (size_t)(end - text);
    mem(p->c, text, 0);
    for (*s = start; len; ++*s)
      if (**s != '_')
        len--;
      else if (digit((*s)[-1]) >= (hex ? 16 : 10) ||
               digit((*s)[1]) >= (hex ? 16 : 10))
        break;
    if (**s == '_')
      error(p, "misplaced separator");
  }
  if (isnan(x))
    error(p, "invalid number");
  return x;
}
static void advance(Parser *p) {
  Token *t = &p->t;
  const char *s = t->next;
  t->previous_line = t->line;
  t->previous = s;
  t->newline = false;
  for (;;) {
    for (int n; ((unsigned char)*s <= ' ' || (unsigned char)*s >= 128) &&
                (n = space(s));
         s += n)
      if (*s == '\n' || *s == '\r') {
        t->newline = true;
        if (*s == '\n' || s[1] != '\n')
          t->line++;
      }
    if (!strncmp(s, "//", 2)) {
      s += strcspn(s, "\r\n");
      continue;
    }
    if (strncmp(s, "/*", 2))
      break;
    s += 2;
    while (*s && strncmp(s, "*/", 2)) {
      if (*s++ == '\n') {
        t->line++;
        t->newline = true;
      }
    }
    if (!*s)
      error(p, "unterminated comment");
    s += 2;
  }
  t->start = s;
  if (!*s)
    t->kind = END;
  else if (isalpha((unsigned char)*s) || *s == '_' || *s == '$' ||
           (unsigned char)*s >= 128) {
    t->kind = ID;
    do
      s++;
    while (isalnum((unsigned char)*s) || *s == '_' || *s == '$' ||
           ((unsigned char)*s >= 128 && !space(s)));
  } else if (isdigit((unsigned char)*s) ||
             (*s == '.' && isdigit((unsigned char)s[1]))) {
    number(p, &s);
    t->kind = NUMBER;
  } else if (*s == '\'' || *s == '"') {
    t->kind = STRING;
    char quote = *s++;
    while (*s && *s != quote) {
      if (*s == '\n' || *s == '\r')
        error(p, "newline in string");
      if (*s == '\\' && s[1]) {
        s++;
        s += *s == '\r' && s[1] == '\n';
        t->line += *s == '\n' || *s == '\r';
      }
      s++;
    }
    if (!*s)
      error(p, "unterminated string");
    s++;
  } else {
    static const char *ops[] = {
        "...", ">>>=", "===", "!==", ">>>", "<<=", ">>=", "**=", "&&=",
        "||=", "?\?=", "==",  "!=",  "=>",  ">=",  "<=",  "++",  "--",
        "+=",  "-=",   "*=",  "/=",  "%=",  "^=",  "|=",  "&=",  "&&",
        "||",  "??",   "?.",  "**",  "<<",  ">>",  NULL};
    t->kind = PUNCT;
    int i = 0;
    while (ops[i] && (*s != *ops[i] || strncmp(s, ops[i], strlen(ops[i]))))
      i++;
    // In a?.5:1 the point belongs to the number.
    bool split = *s == '?' && s[1] == '.' && isdigit((unsigned char)s[2]);
    s += ops[i] && !split ? strlen(ops[i]) : 1;
  }
  t->next = s;
}
static bool is(Parser *p, const char *s) {
  return (size_t)(p->t.next - p->t.start) == strlen(s) &&
         !memcmp(p->t.start, s, strlen(s));
}
static bool eat(Parser *p, const char *s) {
  if (!is(p, s))
    return false;
  advance(p);
  return true;
}
static void expect(Parser *p, const char *s) {
  if (!eat(p, s))
    error(p, s);
}
// Unary and binary operators share spellings, so the caller picks a range.
static Op operator(Parser *p, size_t len, Op first, Op final) {
  for (Op o = first; o <= final; o++) {
    const char *s = op_text[o - OP_ADD];
    if (*s == *p->t.start && strlen(s) == len && !memcmp(p->t.start, s, len))
      return o;
  }
  return OP_NOP;
}
static Obj *share(Parser *p, const char *s, size_t n) {
  Obj *shared = intern(p->c, s, n);
  if (!shared)
    longjmp(*p->fail, 1);
  return shared;
}
static Obj *id(Parser *p) {
  if (p->t.kind != ID)
    error(p, "expected identifier");
  Obj *s = share(p, p->t.start, p->t.next - p->t.start);
  advance(p);
  return s;
}
static const char *const type_names[] = {"any",       "number",  "string",
                                         "boolean",   "object",  "null",
                                         "undefined", "Function"};
static Type annotation(Parser *p, bool result) {
  if (!eat(p, ":"))
    return TY_ANY;
  if (result && eat(p, "void"))
    return TY_UNDEFINED;
  for (size_t i = 0; i < sizeof type_names / sizeof *type_names; i++)
    if (eat(p, type_names[i]))
      return (Type)i;
  error(p, "unknown type annotation");
}
static void check_type(Parser *p, Type expected, Type actual) {
  if (expected == TY_OBJECT && actual == TY_FUNCTION)
    return;
  if (expected && actual && expected != actual) {
    fail(p->c, "TypeError", "%s:%d: expected %s, got %s", p->file,
         p->t.previous_line, type_names[expected], type_names[actual]);
    longjmp(*p->fail, 1);
  }
}
static Symbol *lookup_symbol(Parser *p, Obj *name) {
  for (Symbol *s = p->symbols; s; s = s->prev)
    if (name == s->name)
      return s;
  return NULL;
}
// Keep shadowing declarations as well as annotated bindings. The parser
// owns these records only until compilation finishes (including on error).
static Symbol *bind_type(Parser *p, Obj *name, Type type, bool var) {
  Symbol **link = &p->symbols;
  if (var)
    while (*link && (*link)->owner == p->code && (*link)->scope)
      link = &(*link)->prev;
  Symbol *s = resize(p, NULL, sizeof *s);
  *s = (Symbol){.prev = *link,
                .allocated = p->allocated,
                .name = name,
                .type = type,
                .scope = var ? 0 : p->scope,
                .owner = p->code};
  p->allocated = *link = s;
  return s;
}
static unsigned hex(Parser *p, const char **ptr, int n) {
  unsigned v = 0;
  while (n--) {
    int ch = (unsigned char)*(*ptr)++;
    if (!isxdigit(ch))
      error(p, "invalid escape");
    v = v * 16 + (isdigit(ch) ? ch - '0' : tolower(ch) - 'a' + 10);
  }
  return v;
}
static int emit(Parser *p, Op op, int i, char *s) {
  Code *f = p->code;
  if (f->count == f->cap) {
    if (f->cap > INT_MAX / 2)
      error(p, "program too large");
    f->cap = f->cap ? 2 * f->cap : 16;
    f->ins = resize(p, f->ins, sizeof(Ins) * f->cap);
  }
  f->ins[f->count] = (Ins){.op = op, .line = p->t.line, .i = i, .s = s};
  return f->count++;
}
static int op(Parser *p, Op o) { return emit(p, o, 0, NULL); }
static Ins *last(Parser *p) { return &p->code->ins[p->code->count - 1]; }
static bool skip_group(Parser *);
static void emit_text(Parser *p, const char *s, const char *end) {
  char *out = copy(p, NULL, end - s), *d = out;
  while (s < end) {
    char ch = *s++;
    if (ch == '\r') { // a raw line break, which only templates have
      s += *s == '\n';
      ch = '\n';
    }
    if (ch != '\\') {
      *d++ = ch;
      continue;
    }
    ch = *s++;
    if (isdigit((unsigned char)ch) && (ch != '0' || digit(*s) < 10))
      error(p, "octal escape");
    const char *esc = "bfnrtv0", *at = strchr(esc, ch);
    if (at)
      *d++ = "\b\f\n\r\t\v\0"[at - esc];
    else if (ch == 'x' || ch == 'u') {
      unsigned v = 0;
      if (ch == 'u' && *s == '{') {
        s++;
        do
          v = v * 16 + hex(p, &s, 1);
        while (*s != '}' && v <= 0x10ffff);
        if (*s++ != '}' || v > 0x10ffff)
          error(p, "invalid escape");
      } else
        v = hex(p, &s, ch == 'x' ? 2 : 4);
      d = out + append_char(out, (size_t)(d - out), (int)v);
    } else if (ch == '\r')
      s += *s == '\n';
    else if (!strncmp(s - 1, "\u2028", 3) || !strncmp(s - 1, "\u2029", 3))
      s += 2;
    else if (ch != '\n')
      *d++ = ch;
  }
  *d = 0;
  emit(p, OP_STR, (int)(d - out), out);
}
static void literal(Parser *p) {
  emit_text(p, p->t.start + 1, p->t.next - 1);
  advance(p);
}
// Find the end of the template text after the current token, a quote or a
// brace. The token there is the other quote, or the start of an expression.
static const char *template_text(Parser *p) {
  Token *t = &p->t;
  const char *s = t->next;
  while (*s && *s != '`' && (*s != '$' || s[1] != '{')) {
    s += *s == '\\' && s[1];
    t->line += *s == '\n' || (*s == '\r' && s[1] != '\n');
    s++;
  }
  if (!*s)
    error(p, "unterminated template");
  t->start = s;
  t->next = s + 1 + (*s == '$');
  return s;
}
static void emit_name(Parser *p, Op o, int i, Obj *name) {
  if (o == OP_LOAD && !strcmp(name->str, "arguments"))
    p->code->needs_arguments = true;
  emit(p, o, i, NULL);
  last(p)->literal = hold(name);
}
static void emit_key(Parser *p, Obj *name) { emit_name(p, OP_STR, 0, name); }
// A constant key is shared up front, not looked up on each run.
static void constant_key(Parser *p) {
  Ins *i = last(p);
  if (i->op != OP_STR || i->literal || memchr(i->s, 0, i->i))
    return;
  Key key = make_key(p->c, i->s);
  if (!key.bits)
    longjmp(*p->fail, 1);
  if (!is_index(key))
    i->literal = hold(key_name(key));
}
static void patch(Parser *p, int idx) { p->code->ins[idx].i = p->code->count; }
static void link_jumps(Parser *p, int j, int dest) {
  while (j >= 0) {
    Ins *i = p->code->ins + j;
    j = i->i;
    i->i = dest;
  }
}
// Extend the slash that is the current token to a whole regular expression,
// and give its second slash.
static const char *regex_end(Parser *p) {
  const char *s = p->t.start + 1;
  bool cls = false;
  while (*s && (*s != '/' || cls)) {
    if (*s == '\n' || *s == '\r')
      error(p, "newline in regex");
    if (*s == '\\' && s[1])
      s++;
    else if (*s == '[')
      cls = true;
    else if (*s == ']')
      cls = false;
    s++;
  }
  if (!*s)
    error(p, "unterminated regex");
  const char *end = s++;
  while (isalpha((unsigned char)*s))
    s++;
  p->t.next = s;
  return end;
}
static void regex(Parser *p) {
  const char *start = p->t.start + 1, *end = regex_end(p);
  char *r = copy(p, start, p->t.next - start);
  r[end - start] = 0;
  emit(p, OP_REGEX, 0, r);
  advance(p);
}
// Move from an opening bracket to the closing one without compiling anything.
// Report whether a ... stands directly between them.
static bool skip_inside(Parser *p) {
  static const char *const words[] = {
      "return", "typeof", "case",  "do", "else",  "in",  "instanceof", "new",
      "delete", "void",   "throw", "if", "while", "for", "with"};
  enum { WORDS = sizeof words / sizeof *words, HEADS = WORDS - 4 };
  const char *end = is(p, "(") ? ")" : is(p, "[") ? "]" : "}";
  bool spread = false;
  // A slash divides after an operand, and starts an expression elsewhere.
  bool operand = false, member = false, head = false;
  enter(p);
  advance(p);
  while (!is(p, end)) {
    bool named = member, condition = head;
    member = head = false;
    if (is(p, "(") || is(p, "[") || is(p, "{")) {
      operand = !is(p, "{") && !condition;
      skip_group(p);
      continue;
    }
    if (p->t.kind == END || is(p, ")") || is(p, "]") || is(p, "}"))
      error(p, "unbalanced brackets");
    if (is(p, "`")) {
      while (*template_text(p) == '$')
        skip_inside(p);
      operand = true;
    } else if ((is(p, "/") || is(p, "/=")) && !operand) {
      regex_end(p);
      operand = true;
    } else if (p->t.kind == PUNCT) {
      spread |= is(p, "...");
      member = is(p, ".") || is(p, "?.");
      operand = operand && (is(p, "++") || is(p, "--"));
    } else {
      int word = named || p->t.kind != ID ? WORDS : 0;
      while (word < WORDS && !is(p, words[word]))
        word++;
      operand = word == WORDS;
      head = !operand && word >= HEADS;
    }
    advance(p);
  }
  p->depth--;
  return spread;
}
static bool skip_group(Parser *p) {
  if (!is(p, "(") && !is(p, "[") && !is(p, "{"))
    error(p, "expected bracket");
  bool spread = skip_inside(p);
  advance(p);
  return spread;
}
// Ask about the text ahead without moving. Text that is wrong gives 0, and is
// reported when it is compiled.
static int ahead(Parser *p, int (*look)(Parser *)) {
  jmp_buf fail, *outer = p->fail;
  Token at = p->t;
  int depth = p->depth;
  volatile int result = 0;
  bool guessing = p->guessing;
  p->fail = &fail;
  p->guessing = true;
  if (!setjmp(fail))
    result = look(p);
  p->fail = outer;
  p->guessing = guessing;
  p->t = at;
  p->depth = depth;
  if (p->c->failed)
    longjmp(*outer, 1);
  return result;
}
static Op expr(Parser *, int);
static void statement(Parser *);
static void template(Parser *p) {
  for (bool first = true, more = true; more; first = false) {
    const char *text = p->t.next, *end = template_text(p);
    emit_text(p, text, end);
    if (!first)
      op(p, OP_ADD);
    more = *end == '$';
    advance(p);
    if (more) {
      expr(p, 1);
      if (!is(p, "}"))
        error(p, "}");
      op(p, OP_TEXT);
      op(p, OP_ADD);
    }
  }
}
static void body(Parser *p) {
  expect(p, "{");
  while (!eat(p, "}"))
    statement(p);
}
// Declaration triples live at their source position until all branches
// are patched. Move them to the front and translate absolute targets once.
static void hoist_declarations(Parser *p) {
  Code *f = p->code;
  // A break or continue may precede the first declaration in its block.
  // Resolve those exits once we know which blocks need an environment.
  for (int pc = 0; pc < f->count; pc++) {
    Ins *i = &f->ins[pc];
    if (i->op == OP_LEAVE && i->i && f->ins[i->i - 1].op == OP_NOP)
      i->op = OP_NOP;
  }
  if (!p->hoist)
    return;
  Ins *sorted = resize(p, NULL, sizeof(Ins) * f->count);
  int front = 0, body_start = p->hoist;
  for (int pc = 0; pc < f->count;) {
    Ins *i = f->ins + pc;
    int target = body_start;
    if ((i->op == OP_FN || i->op == OP_UNDEF) && i->i == 1) {
      i->i = 0;
      memcpy(sorted + front, i, 3 * sizeof(Ins));
      front += 3;
      pc += 3;
    } else {
      sorted[body_start] = *i;
      pc++;
      body_start++;
    }
    // After copying the original line, reuse this field as a relocation table.
    i->line = target;
  }
  for (int i = p->hoist; i < f->count; i++) {
    Ins *ins = sorted + i;
    if (((ins->op >= OP_JUMP && ins->op <= OP_TRY) || ins->op == OP_PRESENT) &&
        ins->i < f->count)
      ins->i = f->ins[ins->i].line;
  }
  mem(p->c, f->ins, 0);
  f->ins = sorted;
  f->cap = f->count;
}
static Signature function(Parser *p, const char *start, Obj *name, bool arrow,
                          Obj *single) {
  Signature parent = p->current;
  bool returned = p->returned;
  p->returned = false;
  Signature sig = {0};
  Symbol **param = &sig.params;
  Symbol *saved = p->symbols;
  Code *outer = p->code;
  Loop *loop = p->loop;
  Finally *finally = p->finally;
  int scope = p->scope, tries = p->tries, hoist = p->hoist;
  p->functions++;
  op(p, OP_FN);
  Code *f = resize(p, NULL, sizeof(*f));
  *f = (Code){
      .name = name ? hold(name) : NULL, .arrow = arrow, .owner = p->root};
  last(p)->fn = f;
  p->code = f;
  p->loop = NULL;
  p->finally = NULL;
  p->scope = p->tries = p->hoist = 0;
  Symbol *recursive = name ? bind_type(p, name, TY_ANY, false) : NULL;
  if (!single)
    expect(p, "(");
  if (single || !eat(p, ")")) {
    int cap = 4;
    f->params = resize(p, NULL, sizeof(Obj *) * cap);
    do {
      if (f->argc == cap) {
        cap *= 2;
        f->params = resize(p, f->params, sizeof(Obj *) * cap);
      }
      Obj *arg = single ? single : id(p);
      f->params[f->argc++] = hold(arg);
      sig.typed |= !single && is(p, ":");
      Type type = single ? TY_ANY : annotation(p, false);
      *param = bind_type(p, arg, type, false);
      param = &(*param)->next_param;
    } while (!single && eat(p, ",") && !is(p, ")"));
    if (!single)
      expect(p, ")");
  }
  sig.typed |= !single && is(p, ":");
  sig.result = single ? TY_ANY : annotation(p, true);

  if (recursive)
    recursive->signature = sig;
  p->current = sig;
  if (arrow)
    expect(p, "=>");
  if (arrow && !is(p, "{")) {
    expr(p, 2);
    check_type(p, sig.result, p->value);
    op(p, OP_RETURN);
  } else {
    body(p);
    if (!p->returned)
      check_type(p, sig.result, TY_UNDEFINED);
  }
  p->returned = returned;
  p->current = parent;
  f->source = start;
  f->length = (int)(p->t.previous - start);
  hoist_declarations(p);
  if (f->arrow && f->needs_arguments)
    outer->needs_arguments = true;
  p->symbols = saved;
  p->code = outer;
  p->scope = scope;
  p->loop = loop;
  p->finally = finally;
  p->tries = tries;
  p->hoist = hoist;
  return sig;
}
static bool arrow_params(Parser *p) {
  Token save = p->t;
  bool annotated = false;
  advance(p);
  while (p->t.kind == ID) {
    advance(p);
    if (eat(p, ":") && p->t.kind == ID) {
      annotated = true;
      advance(p);
    }
    if (!eat(p, ","))
      break;
  }
  bool result = eat(p, ")");
  // In cond ? (x) : y => y the colon belongs to the conditional.
  if (result && (annotated || !p->conditional) && eat(p, ":") &&
      p->t.kind == ID)
    advance(p);
  result = result && is(p, "=>");
  p->t = save;
  return result;
}
static void check_arity(Parser *p, Signature sig, int count) {
  if (!sig.typed)
    return;
  int expected = 0;
  for (Symbol *s = sig.params; s; s = s->next_param)
    expected++;
  if (count != expected) {
    fail(p->c, "TypeError", "%s:%d: expected %d arguments, got %d", p->file,
         p->t.line, expected, count);
    longjmp(*p->fail, 1);
  }
}
static int arguments(Parser *p, Signature sig) {
  Symbol *arg = sig.params;
  int n = 0;
  expect(p, "(");
  while (!is(p, ")")) {
    expr(p, 2);
    if (arg) {
      check_type(p, arg->type, p->value);
      arg = arg->next_param;
    }
    n++;
    if (!eat(p, ","))
      break;
  }

  expect(p, ")");
  return n;
}
// A lone function expression takes the name of what it is assigned to.
static bool nameless(Parser *p, int before) {
  Ins *i = last(p);
  return p->code->count == before + 1 && i->op == OP_FN && !i->fn->name;
}
static void name_function(Parser *p, int before, Obj *name) {
  if (nameless(p, before))
    last(p)->fn->name = hold(name);
}
static void collection(Parser *p, bool arr) {
  advance(p);
  op(p, arr ? OP_ARRAY : OP_OBJ);
  int idx = 0;
  const char *end = arr ? "]" : "}";
  while (!eat(p, end)) {
    if (arr && is(p, ",")) {
      // A missing element only counts towards the length.
      op(p, OP_DUP);
      emit_key(p, key_name(p->c->length));
      op(p, OP_NUM);
      last(p)->n = ++idx;
      op(p, OP_SET);
      op(p, OP_POP);
    } else if (arr) {
      op(p, OP_NUM);
      last(p)->n = idx++;
      expr(p, 2);
      op(p, OP_FIELD);
    } else {
      Obj *k = NULL;
      bool proto = false;
      const char *start = p->t.start;
      if (eat(p, "[")) {
        expr(p, 1);
        expect(p, "]");
      } else if (p->t.kind == STRING) {
        literal(p);
        proto = !strcmp(last(p)->s, "__proto__");
      } else if (p->t.kind == NUMBER) {
        const char *digits = p->t.start;
        V text = number_string(p->c, number(p, &digits), 10);
        if (text.tag != STR)
          longjmp(*p->fail, 1);
        emit(p, OP_STR, (int)text.o->len, copy(p, text.o->str, text.o->len));
        advance(p);
      } else {
        k = id(p);
        proto = !strcmp(k->str, "__proto__");
        emit_key(p, k);
      }
      constant_key(p);
      proto = proto && is(p, ":");
      if (proto)
        op(p, OP_POP);
      int before = p->code->count;
      if (eat(p, ":"))
        expr(p, 2);
      else if (is(p, "(")) {
        function(p, start, NULL, false, NULL);
        last(p)->fn->method = true;
      } else if (k)
        emit_name(p, OP_LOAD, 0, k);
      else
        error(p, "expected property value");
      Ins *key = p->code->ins + before - 1;
      if (key->op == OP_STR && key->literal)
        name_function(p, before, key->literal);
      bool unnamed = !proto && nameless(p, before);
      emit(p, proto ? OP_PROTO : OP_FIELD, unnamed, NULL);
    }
    if (!eat(p, ",")) {
      expect(p, end);
      break;
    }
  }
}
static Ins reference(Parser *p, Op ref) {
  if (ref != OP_GET && ref != OP_LOAD)
    error(p, "invalid assignment target");
  Ins ins = *last(p);
  release(p->c, ins.literal);
  p->code->count--;
  return ins;
}
// Inference informs reads. Only annotations constrain writes, leaving
// untyped JavaScript errors (including writes to const) to the VM.
static Type write_type(Parser *p, Ins target) {
  Symbol *s = target.op == OP_LOAD ? lookup_symbol(p, target.literal) : NULL;
  return s ? s->type : TY_ANY;
}
static void emit_update(Parser *p, Ins target, int amount) {
  if (target.op == OP_LOAD)
    emit_name(p, OP_UPDATE, amount, target.literal);
  else
    emit(p, OP_UPDATE, amount, NULL);
}
static void update(Parser *p, Op ref, int amount) {
  Ins ins = reference(p, ref);
  check_type(p, TY_NUMBER, write_type(p, ins));
  emit_update(p, ins, amount);
  advance(p);
}
static Op primary(Parser *p) {
  Type value = TY_ANY;
  Signature callee = {0};
  Op ref = OP_POP;
  p->callee = callee;
  if (is(p, "++") || is(p, "--")) {
    int delta = is(p, "++") ? 1 : -1;
    advance(p);
    Ins ins = reference(p, expr(p, 15));
    check_type(p, TY_NUMBER, write_type(p, ins));
    p->value = TY_NUMBER;
    emit_update(p, ins, delta);
    return ref;
  }
  if (eat(p, "delete")) {
    Op target = expr(p, 15);
    if (target != OP_GET && target != OP_CHAIN)
      error(p, "delete requires property");
    last(p)->op = OP_DEL;
    if (target == OP_CHAIN) {
      int end = op(p, OP_DEFAULT); // nothing there to delete
      emit(p, OP_BOOL, 1, NULL);
      patch(p, end);
    }
    p->callee = (Signature){0};
    p->value = TY_BOOLEAN;
    return ref;
  }
  Op prefix = operator(p, p->t.next - p->t.start, OP_PLUS, OP_VOID);
  if (prefix != OP_NOP) {
    advance(p);
    if (expr(p, 15) == OP_LOAD && prefix == OP_TYPEOF)
      last(p)->i = 1;
    op(p, prefix);
    p->callee = (Signature){0};
    p->value = prefix == OP_TYPEOF ? TY_STRING
               : prefix == OP_VOID ? TY_UNDEFINED
               : prefix == OP_NOT  ? TY_BOOLEAN
                                   : TY_NUMBER;
    return ref;
  }
  bool construct = eat(p, "new");
  int first = p->code->count, chain = -1;
  const char *start = p->t.start;
  if (is(p, "(") && arrow_params(p)) {
    callee = function(p, start, NULL, true, NULL);
    value = TY_FUNCTION;
  } else if (eat(p, "(")) {
    ref = expr(p, 1);
    value = p->value;
    callee = p->callee;
    expect(p, ")");
  } else if (is(p, "[") || is(p, "{")) {
    collection(p, is(p, "["));
    value = TY_OBJECT;
  } else if (eat(p, "function")) {
    Obj *name = p->t.kind == ID ? id(p) : NULL;
    callee = function(p, start, name, false, NULL);
    value = TY_FUNCTION;
    last(p)->fn->needs_name = name != NULL;
  } else if (is(p, "/") || is(p, "/="))
    regex(p);
  else if (p->t.kind == NUMBER) {
    op(p, OP_NUM);
    value = TY_NUMBER;
    const char *digits = p->t.start;
    last(p)->n = number(p, &digits);
    advance(p);
  } else if (p->t.kind == STRING) {
    value = TY_STRING;
    literal(p);
  } else if (is(p, "`")) {
    value = TY_STRING;
    template(p);
  } else if (is(p, "true") || is(p, "false")) {
    value = TY_BOOLEAN;
    emit(p, OP_BOOL, is(p, "true"), NULL);
    advance(p);
  } else if (eat(p, "this"))
    op(p, OP_THIS);
  else if (eat(p, "null")) {
    value = TY_NULL;
    op(p, OP_NULL);
  } else if (eat(p, "undefined")) {
    value = TY_UNDEFINED;
    op(p, OP_UNDEF);
  } else {
    Obj *name = id(p);
    if (is(p, "=>")) {
      callee = function(p, start, NULL, true, name);
      value = TY_FUNCTION;
    } else {
      Symbol *binding = lookup_symbol(p, name);
      if (binding) {
        value = binding->type ? binding->type : binding->inferred;
        callee = binding->signature;
      }
      emit_name(p, OP_LOAD, 0, name);
      ref = OP_LOAD;
    }
  }
  for (;;) {
    if (construct && is(p, "?."))
      error(p, "new with ?.");
    bool optional = eat(p, "?.");
    if (optional && !is(p, "("))
      chain = emit(p, OP_CHAIN, chain, NULL);
    if (optional ? p->t.kind == ID : eat(p, ".")) {
      emit_key(p, id(p));
      op(p, OP_GET);
      ref = OP_GET;
    } else if (eat(p, "[")) {
      expr(p, 1);
      expect(p, "]");
      constant_key(p);
      op(p, OP_GET);
      ref = OP_GET;
    } else if (construct) {
      int n = is(p, "(") ? arguments(p, callee) : 0;
      check_arity(p, callee, n);
      emit(p, OP_NEW, n, NULL);
      construct = false;
      ref = OP_POP;
    } else if (is(p, "(")) {
      if (ref == OP_CHAIN)
        for (int i = first; i < p->code->count; i++)
          if (p->code->ins[i].op == OP_CHAIN &&
              p->code->ins[i].i == p->code->count)
            p->code->ins[i].n = (int)p->code->ins[i].n | CHAIN_METHOD;
      if (ref == OP_GET || ref == OP_CHAIN)
        last(p)->op = OP_METHOD;
      else {
        op(p, OP_UNDEF);
        op(p, OP_SWAP);
      }
      if (optional) {
        chain = emit(p, OP_CHAIN, chain, NULL);
        last(p)->n = CHAIN_CALL;
      }
      int n = arguments(p, callee);
      check_arity(p, callee, n);
      emit(p, OP_CALL, n, NULL);
      ref = OP_POP;
      value = chain < 0 ? callee.result : TY_ANY;
      callee = (Signature){0};
      continue;
    } else if (optional)
      error(p, "expected property after ?.");
    else
      break;
    value = TY_ANY;
    callee = (Signature){0};
  }
  if (chain >= 0) {
    link_jumps(p, chain, p->code->count);
    ref = ref == OP_GET ? OP_CHAIN : OP_POP;
  }
  if (!p->t.newline && (is(p, "++") || is(p, "--"))) {
    value = TY_NUMBER;
    update(p, ref, is(p, "++") ? 2 : -2);
    ref = OP_POP;
  }
  p->value = value;
  p->callee = callee;
  return ref;
}
static int precedence(Parser *p) {
  static const char *groups[] = {NULL,
                                 ",",
                                 "= += -= *= /= %= &= |= ^= <<= >>= >>>= **= "
                                 "&&= ||= ?\?=",
                                 "?",
                                 "|| ??",
                                 "&&",
                                 "|",
                                 "^",
                                 "&",
                                 "== === != !==",
                                 "< <= > >= instanceof in",
                                 "<< >> >>>",
                                 "+ -",
                                 "* / %",
                                 "**"};
  size_t len = p->t.next - p->t.start;
  if (!len || len > 10)
    return 0;
  for (int i = 1; i <= 14; i++)
    for (const char *s = groups[i]; *s;) {
      size_t n = strcspn(s, " ");
      if (n == len && !memcmp(s, p->t.start, n))
        return i;
      s += n;
      if (*s)
        s++;
    }
  return 0;
}
static Type binary_type(Op op, Type a, Type b) {
  if (op >= OP_LT && op <= OP_IN)
    return TY_BOOLEAN;
  if (op == OP_ADD) {
    if (a == TY_STRING || b == TY_STRING)
      return TY_STRING;
    if (!a || !b || a == TY_OBJECT || b == TY_OBJECT)
      return TY_ANY;
  }
  return TY_NUMBER;
}
// Jump if the value settles the logical operator ahead, or drop the value.
static int settle(Parser *p) {
  if (*p->t.start == '?')
    return op(p, OP_NULLISH);
  op(p, OP_DUP);
  int end = op(p, *p->t.start == '|' ? OP_JT : OP_JF);
  op(p, OP_POP);
  return end;
}
// A reference ends in LOAD or GET until the next operator resolves its use.
static Op expr(Parser *p, int min) {
  enter(p);
  Op ref = primary(p);
  bool coalesced = false, combined = false;
  for (;;) {
    int prec = precedence(p);
    if (prec < min)
      break;
    Type left = p->value;
    if (prec == 1) {
      advance(p);
      op(p, OP_POP);
      expr(p, 2);
    } else if (prec == 2) {
      Ins target = reference(p, ref);
      size_t len = p->t.next - p->t.start;
      Op compound = operator(p, len - 1, OP_ADD, OP_USHR);
      bool logical = is(p, "&&=") || is(p, "||=") || is(p, "?\?=");
      if (compound != OP_NOP || logical) {
        if (ref == OP_GET) {
          op(p, OP_DUP2);
          op(p, OP_GET);
        } else
          emit_name(p, OP_LOAD, 0, target.literal);
      }
      int settled = logical ? settle(p) : 0;
      advance(p);
      int before = p->code->count;
      expr(p, 2);
      if (compound == OP_NOP && ref == OP_LOAD)
        name_function(p, before, target.literal);
      if (compound != OP_NOP) {
        p->value = binary_type(compound, left, p->value);
        op(p, compound);
      }
      check_type(p, write_type(p, target), p->value);
      if (ref == OP_GET)
        op(p, OP_SET);
      else
        emit_name(p, OP_STORE, 0, target.literal);
      if (logical) {
        int end = op(p, OP_JUMP);
        patch(p, settled);
        for (int i = 0; i < 2 && ref == OP_GET; i++) {
          op(p, OP_SWAP); // drop the object and the key
          op(p, OP_POP);
        }
        patch(p, end);
        if (left != p->value)
          p->value = TY_ANY;
      }
    } else if (prec == 3) {
      advance(p);
      int no = op(p, OP_JF);
      p->conditional++;
      expr(p, 2);
      p->conditional--;
      Type yes = p->value;
      expect(p, ":");
      int end = op(p, OP_JUMP);
      patch(p, no);
      expr(p, 2);
      if (yes != p->value)
        p->value = TY_ANY;
      patch(p, end);
    } else if (prec <= 5) {
      bool coalesce = is(p, "??");
      coalesced |= coalesce;
      combined |= !coalesce;
      if (coalesced && combined)
        error(p, "?? needs parentheses beside || and &&");
      int end = settle(p);
      advance(p);
      expr(p, coalesce ? 6 : prec + 1);
      if (left != p->value)
        p->value = TY_ANY;
      patch(p, end);
    } else {
      Op infix = operator(p, p->t.next - p->t.start, OP_ADD, OP_IN);
      advance(p);
      expr(p, prec + (prec != 14));
      p->value = binary_type(infix, left, p->value);
      op(p, infix);
    }
    ref = OP_POP;
    p->callee = (Signature){0};
  }
  p->depth--;
  return ref;
}
static void semi(Parser *p) {
  if (!eat(p, ";") && !p->t.newline && p->t.kind != END && !is(p, "}"))
    error(p, "expected semicolon");
}
static void paren(Parser *p) {
  expect(p, "(");
  expr(p, 1);
  expect(p, ")");
}
static int declaration(Parser *p) {
  if (eat(p, "var"))
    return 2;
  if (eat(p, "const"))
    return 1;
  if (eat(p, "let"))
    return 0;
  return -1;
}
static void define_name(Parser *p, int kind, Obj *name) {
  if (p->scope && (kind == 0 || kind == 1))
    p->code->ins[p->scope - 1].op = OP_ENTER;
  emit_name(p, kind < 0 ? OP_STORE : OP_DEF, kind, name);
  op(p, OP_POP);
}
static void predeclare(Parser *p, Obj *name) {
  emit(p, OP_UNDEF, 1, NULL);
  define_name(p, 3, name);
  p->hoist += 3;
}
static void bindings(Parser *p, int kind, Obj *name) {
  for (;;) {
    bool infer = kind == 1 && !is(p, ":");
    Type type = annotation(p, false);
    Symbol *binding = bind_type(p, name, type, kind == 2);
    if (kind == 2)
      predeclare(p, name);
    if (eat(p, "=")) {
      int before = p->code->count;
      expr(p, 2);
      name_function(p, before, name);
      check_type(p, type, p->value);
      if (infer)
        binding->inferred = p->value;
      binding->signature = p->callee;
      define_name(p, kind, name);
    } else if (kind == 1)
      error(p, "missing initializer");
    else if (kind != 2) {
      op(p, OP_UNDEF);
      define_name(p, kind, name);
    }
    if (!eat(p, ","))
      break;
    name = id(p);
  }
}
static void scope(Parser *p) {
  // One-based instruction indices link each scope to its parent.
  p->scope = emit(p, OP_NOP, p->scope, NULL) + 1;
}
static void leave(Parser *p) {
  while (p->symbols && p->symbols->owner == p->code &&
         p->symbols->scope == p->scope)
    p->symbols = p->symbols->prev;
  emit(p, OP_LEAVE, p->scope, NULL);
  p->scope = p->code->ins[p->scope - 1].i;
}
static Loop open_loop(Parser *p, int kind) {
  return (Loop){.outer = p->loop,
                .kind = kind,
                .depth = p->loop ? p->loop->depth + 1 : 0,
                .breaks = -1,
                .continues = -1,
                .scope = p->scope,
                .tries = p->tries};
}
// Go where break or continue leads, or return the value on the stack if there
// is no loop. A finally block on the way comes first, and goes on from there.
static void jump_out(Parser *p, Loop *l, bool again) {
  Finally *f = p->finally;
  if (f && l && l->depth > (f->loop ? f->loop->depth : -1))
    f = NULL;
  if (!f && !l) {
    op(p, OP_RETURN);
    return;
  }
  for (int i = f ? f->tries : l->tries; i < p->tries; i++)
    op(p, OP_ENDTRY);
  for (int i = p->scope, end = f ? f->scope : l->scope; i != end;
       i = p->code->ins[i - 1].i)
    emit(p, OP_LEAVE, i, NULL);
  int *head;
  if (!f)
    head = again ? &l->continues : &l->breaks;
  else {
    int way = l ? LEAVE_LOOP + 2 * l->depth + again : LEAVE_RETURNING;
    if (l)
      op(p, OP_UNDEF);
    op(p, OP_NUM);
    last(p)->n = way;
    f->ways[way] = true;
    head = &f->entries;
  }
  *head = emit(p, OP_JUMP, *head, NULL);
}
static void loop_body(Parser *p, int next, bool post) {
  Loop loop = open_loop(p, LOOP);
  p->loop = &loop;
  statement(p);
  if (post) {
    link_jumps(p, loop.continues, p->code->count);
    expect(p, "while");
    paren(p);
    eat(p, ";");
    emit(p, OP_JT, next, NULL);
  } else {
    link_jumps(p, loop.continues, next);
    emit(p, OP_JUMP, next, NULL);
  }
  link_jumps(p, loop.breaks, p->code->count);
  p->loop = loop.outer;
}
static void for_each(Parser *p, int kind, Obj *name, bool values) {
  Obj *items = share(p, "#items", 6), *index = share(p, "#index", 6);
  if (kind == 2)
    predeclare(p, name);
  expr(p, 1);
  expect(p, ")");
  op(p, values ? OP_ITEMS : OP_KEYS);
  define_name(p, 0, items);
  op(p, OP_NUM);
  last(p)->n = 0;
  define_name(p, 0, index);
  bool lexical = kind == 0 || kind == 1;
  int next = p->code->count;
  if (lexical) {
    int first = op(p, OP_JUMP);
    next = op(p, OP_LEAVE); // Release the previous iteration on continue.
    patch(p, first);
  }
  int start = p->code->count;
  emit_name(p, OP_LOAD, 0, index);
  emit_name(p, OP_LOAD, 0, items);
  emit_key(p, key_name(p->c->length));
  op(p, OP_GET);
  op(p, OP_LT);
  int done = op(p, OP_JF);
  emit_name(p, OP_LOAD, 0, items);
  emit_name(p, OP_UPDATE, 2, index);
  op(p, OP_GET);
  if (!values) {
    emit_name(p, OP_LOAD, 0, items);
    emit(p, OP_PRESENT, start, NULL);
  }
  if (lexical)
    scope(p);
  if (kind >= 0)
    bind_type(p, name, TY_ANY, kind == 2);
  define_name(p, kind, name);
  loop_body(p, next, false);
  if (lexical)
    leave(p); // break

  patch(p, done);
}
static void for_loop(Parser *p) {
  expect(p, "(");
  scope(p);
  int kind = declaration(p);
  int before_init = p->functions;
  Token save = p->t;
  if (p->t.kind == ID) {
    Obj *name = id(p);
    bool values = eat(p, "of");
    if (values || eat(p, "in")) {
      for_each(p, kind, name, values);
      leave(p);
      return;
    }
    if (kind >= 0)
      bindings(p, kind, name);
    else
      p->t = save;
  } else if (kind >= 0)
    error(p, "expected loop variable");
  if (kind < 0 && !is(p, ";")) {
    expr(p, 1);
    op(p, OP_POP);
  }
  expect(p, ";");
  // Initializer closures keep the original bindings, before the first test.
  if (kind == 0 && before_init != p->functions)
    op(p, OP_CLONE_SCOPE);
  int before_loop = p->functions;
  int start = p->code->count, done = -1;
  if (!is(p, ";")) {
    expr(p, 1);
    done = op(p, OP_JF);
  }
  expect(p, ";");
  int body_jump = op(p, OP_JUMP), step = p->code->count;
  if (kind == 0)
    op(p, OP_CLONE_SCOPE);
  if (!is(p, ")")) {
    expr(p, 1);
    op(p, OP_POP);
  }
  expect(p, ")");
  emit(p, OP_JUMP, start, NULL);
  patch(p, body_jump);
  loop_body(p, step, false);
  if (kind == 0 && before_loop == p->functions)
    p->code->ins[step].op = OP_NOP;
  if (done >= 0)
    patch(p, done);
  leave(p);
}
static bool at_label(Parser *p) {
  return p->t.kind == ID && *skip_space(p->t.next) == ':';
}
static void labelled(Parser *p) {
  Loop here = open_loop(p, LABEL);
  here.label = id(p);
  advance(p);
  for (Loop *l = p->loop; l; l = l->outer)
    if (l->label == here.label)
      error(p, "label is in use");
  Token at = p->t;
  while (at_label(p)) {
    advance(p);
    advance(p);
  }
  here.repeats = is(p, "for") || is(p, "while") || is(p, "do");
  p->t = at;
  p->loop = &here;
  statement(p);
  link_jumps(p, here.breaks, p->code->count);
  p->loop = here.outer;
}
static void leave_loop(Parser *p, bool again) {
  Obj *label = p->t.kind == ID && !p->t.newline ? id(p) : NULL;
  Loop *l = p->loop, *loop = NULL; // the loop inside of l
  for (; l; l = l->outer) {
    if (l->kind == LOOP)
      loop = l;
    if (label ? l->label == label
              : l->kind == LOOP || (l->kind == SWITCH && !again))
      break;
  }
  if (!l || (label && again && !l->repeats))
    error(p, label ? "no such label" : "outside loop");
  jump_out(p, again ? loop : l, again);
}
// Tests and bodies alternate. The value waits on the stack between tests, and
// each body starts by falling out of the one before.
static void switch_statement(Parser *p) {
  paren(p);
  scope(p);
  Loop here = open_loop(p, SWITCH);
  p->loop = &here;
  int next = op(p, OP_JUMP), otherwise = -1;
  expect(p, "{");
  while (!eat(p, "}")) {
    if (eat(p, "case")) {
      int fall = op(p, OP_JUMP);
      patch(p, next);
      op(p, OP_DUP);
      expr(p, 1);
      op(p, OP_SAME);
      next = op(p, OP_JF);
      op(p, OP_POP);
      patch(p, fall);
      expect(p, ":");
    } else if (is(p, "default") && otherwise < 0) {
      advance(p);
      expect(p, ":");
      otherwise = p->code->count;
    } else
      error(p, "expected case");
    while (!is(p, "case") && !is(p, "default") && !is(p, "}"))
      statement(p);
  }
  here.breaks = emit(p, OP_JUMP, here.breaks, NULL);
  patch(p, next);
  op(p, OP_POP);
  if (otherwise >= 0)
    emit(p, OP_JUMP, otherwise, NULL);
  link_jumps(p, here.breaks, p->code->count);
  p->loop = here.outer;
  leave(p);
}
static void catch_clause(Parser *p) {
  scope(p);
  if (eat(p, "(")) {
    Obj *caught = id(p);
    bind_type(p, caught, TY_ANY, false);
    define_name(p, 0, caught);
    expect(p, ")");
  } else
    op(p, OP_POP);
  body(p);
  leave(p);
}
static void block(Parser *p) {
  scope(p);
  body(p);
  leave(p);
}
// Every way out of the statement enters the block with a value and the way.
// Both are kept in a scope, so that leaving the block early drops them.
static void finally_block(Parser *p, Finally *f) {
  Obj *value = share(p, "#value", 6), *way = share(p, "#way", 4);
  bool discard = p->discard;
  scope(p);
  define_name(p, 0, way);
  define_name(p, 0, value);
  p->discard = true;
  block(p);
  p->discard = discard;
  for (int i = LEAVE_THROWING; i < LEAVE_LOOP + 2 * NESTING + 2; i++) {
    if (!f->ways[i])
      continue;
    emit_name(p, OP_LOAD, 0, way);
    op(p, OP_NUM);
    last(p)->n = i;
    op(p, OP_SAME);
    int other = op(p, OP_JF);
    if (i < LEAVE_LOOP)
      emit_name(p, OP_LOAD, 0, value);
    Loop *l = i < LEAVE_LOOP ? NULL : p->loop;
    while (l && l->depth != (i - LEAVE_LOOP) / 2)
      l = l->outer;
    if (i == LEAVE_THROWING)
      op(p, OP_THROW);
    else
      jump_out(p, l, l && (i - LEAVE_LOOP) % 2);
    patch(p, other);
  }
  leave(p);
}
enum { CATCH = 1, FINALLY = 2 };
static int try_parts(Parser *p) {
  skip_group(p);
  int parts = 0;
  if (eat(p, "catch")) {
    parts = CATCH;
    if (is(p, "("))
      skip_group(p);
    skip_group(p);
  }
  return parts | (is(p, "finally") ? FINALLY : 0);
}
static void try_statement(Parser *p) {
  int parts = ahead(p, try_parts), always = 0;
  Finally f = {.outer = p->finally,
               .loop = p->loop,
               .entries = -1,
               .scope = p->scope,
               .tries = p->tries,
               .ways[LEAVE_THROWING] = true};
  if (parts & FINALLY) {
    always = op(p, OP_TRY);
    p->finally = &f;
    p->tries++;
  }
  if (parts == FINALLY)
    block(p);
  else {
    int handler = op(p, OP_TRY);
    p->tries++;
    block(p);
    p->tries--;
    op(p, OP_ENDTRY);
    int end = op(p, OP_JUMP);
    patch(p, handler);
    expect(p, "catch");
    catch_clause(p);
    patch(p, end);
  }
  if (!(parts & FINALLY))
    return;
  p->finally = f.outer;
  p->tries = f.tries;
  op(p, OP_ENDTRY);
  op(p, OP_UNDEF);
  op(p, OP_NUM);
  last(p)->n = LEAVE_NORMALLY;
  f.entries = emit(p, OP_JUMP, f.entries, NULL);
  patch(p, always);
  op(p, OP_NUM);
  last(p)->n = LEAVE_THROWING;
  link_jumps(p, f.entries, p->code->count);
  expect(p, "finally");
  finally_block(p, &f);
}
static void statement(Parser *p) {
  enter(p);
  const char *start = p->t.start;
  int kind = declaration(p);
  if (kind >= 0) {
    bindings(p, kind, id(p));
    semi(p);
  } else if (eat(p, ";")) {
  } else if (is(p, "{"))
    block(p);
  else if (eat(p, "function")) {
    Obj *name = id(p);
    Signature sig = function(p, start, name, false, NULL);
    bind_type(p, name, TY_ANY, false)->signature = sig;
    if (p->scope)
      define_name(p, 0, name);
    else {
      last(p)->i = 1;
      define_name(p, 2, name);
      p->hoist += 3;
    }
  } else if (eat(p, "if")) {
    paren(p);
    int no = op(p, OP_JF);
    statement(p);
    if (eat(p, "else")) {
      int end = op(p, OP_JUMP);
      patch(p, no);
      statement(p);
      patch(p, end);
    } else
      patch(p, no);
  } else if (eat(p, "while")) {
    int start = p->code->count;
    paren(p);
    int done = op(p, OP_JF);
    loop_body(p, start, false);
    patch(p, done);
  } else if (eat(p, "do"))
    loop_body(p, p->code->count, true);
  else if (eat(p, "for"))
    for_loop(p);
  else if (is(p, "continue") || is(p, "break")) {
    bool again = is(p, "continue");
    advance(p);
    leave_loop(p, again);
    semi(p);
  } else if (eat(p, "switch"))
    switch_statement(p);
  else if (eat(p, "return")) {
    if (p->code->script)
      error(p, "return outside function");
    p->returned = true;
    p->value = TY_UNDEFINED;
    if (is(p, ";") || is(p, "}") || p->t.newline || p->t.kind == END)
      op(p, OP_UNDEF);
    else
      expr(p, 1);
    check_type(p, p->current.result, p->value);
    jump_out(p, NULL, false);
    semi(p);
  } else if (eat(p, "throw")) {
    if (p->t.newline)
      error(p, "newline after throw");
    expr(p, 1);
    op(p, OP_THROW);
    semi(p);
  } else if (eat(p, "try"))
    try_statement(p);
  else if (at_label(p))
    labelled(p);
  else {
    expr(p, 1);
    op(p, p->code->script && !p->discard ? OP_RESULT : OP_POP);
    semi(p);
  }
  p->depth--;
}
static bool parse(Parser *p, const char *src, size_t len) {
  jmp_buf fail;
  p->fail = &fail;
  if (setjmp(fail))
    return false;
  if (len > INT_MAX || memchr(src, 0, len))
    error(p, "invalid source");
  p->t.next = copy(p, src, len);
  advance(p);
  while (p->t.kind != END)
    statement(p);
  hoist_declarations(p);
  return true;
}
Code *compile(Ctx *c, const char *src, size_t len, const char *file) {
  Code *f = mem(c, NULL, sizeof(*f));
  if (!f)
    return NULL;
  *f = (Code){.script = true, .owner = f};
  Parser p = {.c = c,
              .code = f,
              .root = f,
              .file = file ? file : "<script>",
              .t.line = 1};
  bool ok = parse(&p, src, len);
  while (p.allocated) {
    Symbol *s = p.allocated;
    p.allocated = s->allocated;
    mem(c, s, 0);
  }
  if (!ok) {
    free_code(c, f);
    return NULL;
  }
  return f;
}
