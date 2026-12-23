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
typedef enum { END, ID, PRIVATE_ID, NUMBER, STRING, PUNCT } Kind;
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
  bool typed, rest;
  int count, required;
} Signature;
// How a name is declared, or that it is only assigned to. DEF knows the kinds
// up to VAR_IF_MISSING, and treats the others like let.
enum {
  ASSIGNED = -1,
  LET,
  CONST,
  VAR,
  VAR_IF_MISSING,
  PARAM,
  CAUGHT,         // the only name of a catch clause
  BLOCK_FUNCTION, // elsewhere a function is a VAR
  OWN_NAME,       // of a function expression, which any other replaces
  PRIVATE_NAME
};
typedef struct Symbol {
  struct Symbol *prev, *allocated;
  struct Symbol *outer; // the next of the same name
  Obj *name;
  int kind, position; // the number of instructions before it, or for a wanted
                      // private name its line
  bool unset;         // until its DEF has run
  int access;         // of a private name: GETTER, SETTER, STATIC
  Type type, inferred;
  bool annotated;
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
  // No brackets before plain hold a pattern or parameters. Patterns counts
  // those that were found to.
  const char *plain;
  int patterns;
  int depth, scope, tries, functions;
  int hoist, inner; // instructions to move, and those among them in blocks
  bool discard;     // statement values, as in a finally block
  Loop *loop;
  Finally *finally;
  Symbol *symbols, *vars, *allocated; // vars has those of kind VAR
  Symbol *wanted; // private names used before any class around declares them
  Type value;
  Signature callee, current;
  bool returned;
  bool strict; // in a class
  bool method; // or in an arrow function there, where super.x has a meaning
  bool making; // the same for the constructor of a subclass and super()
  int conditional;
  struct {
    Code *in, *class;
    int start, end;
    int naming; // before anything runs that can see the name, or -1
  } anonymous;  // the last class without a name, and where its instructions are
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
    Op op = f->ins[i].op;
    if (op == OP_FN || op == OP_CLASS || op == OP_INIT)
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
static bool starts_name(const char *s) {
  return isalpha((unsigned char)*s) || *s == '_' || *s == '$' ||
         (unsigned char)*s >= 128;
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
  else if (starts_name(s) || (*s == '#' && starts_name(s + 1))) {
    t->kind = *s == '#' ? PRIVATE_ID : ID;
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
  } else if (strchr("()[]{},;:", *s)) {
    t->kind = PUNCT;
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
static bool spells(const Token *t, const char *s) {
  size_t n = strlen(s);
  return (size_t)(t->next - t->start) == n && !memcmp(t->start, s, n);
}
// The first character is enough to tell most tokens apart.
static inline bool is(Parser *p, const char *s) {
  return *p->t.start == *s && spells(&p->t, s);
}
static inline bool eat(Parser *p, const char *s) {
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
// Take the symbols off a list down to the given one.
static void drop_symbols(Symbol **list, Symbol *last) {
  for (Symbol *s; (s = *list) != last; *list = s->prev)
    if (s->name)
      s->name->symbol = s->outer;
}
static _Noreturn void repeated(Parser *p, Obj *name) {
  char text[128];
  snprintf(text, sizeof text, "Identifier '%s' has already been declared",
           name->str);
  error(p, text);
}
// A var belongs to the function, so it also meets the names of the blocks it
// is in. A later let there meets the var.
static void check_repeated(Parser *p, Obj *name, int kind) {
  for (Symbol *s = name->symbol; s && s->owner == p->code; s = s->outer) {
    if (s->kind == OWN_NAME)
      return;
    bool var = s->kind == VAR, allowed;
    if (kind == VAR)
      allowed = var || s->kind == PARAM || s->kind == CAUGHT;
    else if (var)
      allowed = s->position < p->scope;
    else
      allowed = s->scope != p->scope || (kind == PARAM && s->kind == PARAM) ||
                (kind == BLOCK_FUNCTION && s->kind == kind && p->c->compat &&
                 !p->strict);
    if (!allowed)
      repeated(p, name);
    if (var || (kind != VAR && s->scope == p->scope))
      return; // since that one was compared to the others
  }
}
// Keep shadowing declarations as well as annotated bindings. The parser
// owns these records only until compilation finishes (including on error).
static Symbol *bind_type(Parser *p, Obj *name, Type type, int kind) {
  bool var = kind == VAR;
  Symbol **link = var ? &p->vars : &p->symbols, *none = NULL, **same = &none;
  if (name) {
    check_repeated(p, name, kind);
    same = &name->symbol;
  }
  while (var && *same && (*same)->owner == p->code && (*same)->scope)
    same = &(*same)->outer;
  Symbol *s = resize(p, NULL, sizeof *s);
  *s = (Symbol){.prev = *link,
                .allocated = p->allocated,
                .outer = *same,
                .name = name,
                .type = type,
                .kind = kind,
                .position = p->code->count,
                .scope = var ? 0 : p->scope,
                .owner = p->code};
  p->allocated = *link = *same = s;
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
  f->ins[f->count] =
      (Ins){.op = op, .line = p->t.line, .i = i, .strict = p->strict, .s = s};
  return f->count++;
}
static int op(Parser *p, Op o) { return emit(p, o, 0, NULL); }
static Ins *last(Parser *p) { return &p->code->ins[p->code->count - 1]; }
static bool skip_inside(Parser *);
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
// Move to the given closing bracket, or perhaps a comma, without compiling
// anything. Report whether a ... stands directly before it.
static bool skip_until(Parser *p, const char *end, bool comma) {
  static const char *const words[] = {
      "return", "typeof", "case",  "do", "else",  "in",  "instanceof", "new",
      "delete", "void",   "throw", "if", "while", "for", "with"};
  enum { WORDS = sizeof words / sizeof *words, HEADS = WORDS - 4 };
  bool spread = false;
  // A slash divides after an operand, and starts an expression elsewhere.
  bool operand = false, member = false, head = false;
  while (!is(p, end) && !(comma && is(p, ","))) {
    bool named = member, condition = head;
    member = head = false;
    if (is(p, "(") || is(p, "[") || is(p, "{")) {
      bool parens = is(p, "(");
      operand = !is(p, "{") && !condition;
      skip_group(p);
      p->patterns += is(p, "=") || is(p, "=>") || (parens && is(p, ":"));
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
  return spread;
}
static bool skip_inside(Parser *p) {
  const char *end = is(p, "(") ? ")" : is(p, "[") ? "]" : "}";
  enter(p);
  advance(p);
  bool spread = skip_until(p, end, false);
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
static void pattern(Parser *, int kind);
static void scope(Parser *);
static void leave(Parser *);
static void define_name(Parser *, int kind, Obj *name);
static void semi(Parser *);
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
// List the names in the current scope that start out unset, of the given sorts,
// or its private names. Of p->vars, list all.
enum { PARAMETERS = 1, VARIABLES = 2, PRIVATES = 4 };
static Obj **scope_names(Parser *p, Symbol *from, int sorts) {
  Obj **names = NULL;
  for (int round = 0, n = 0; round < 2; round++) {
    if (round) {
      if (!n)
        break;
      names = (Obj **)(void *)copy(p, NULL, sizeof(Obj *) * (size_t)(n + 1));
      names[n] = NULL;
    }
    for (Symbol *s = from; s && s->owner == p->code && s->scope == p->scope;
         s = s->prev) {
      int sort = s->kind == PARAM          ? PARAMETERS
                 : s->kind == PRIVATE_NAME ? PRIVATES
                                           : VARIABLES;
      if ((s->unset || s->kind == VAR || sort == PRIVATES) && sorts & sort) {
        if (round)
          names[--n] = s->name;
        else
          n++;
      }
    }
  }
  return names;
}
// Declaration triples live at their source position until all branches
// are patched. Move them to the start of their function, though after the code
// for parameters, or of their block. Translate absolute targets once.
static void hoist_declarations(Parser *p, int prologue) {
  Code *f = p->code;
  // A break or continue may precede the first declaration in its block.
  // Resolve those exits once we know which blocks need an environment.
  for (int pc = 0; pc < f->count; pc++) {
    Ins *i = &f->ins[pc];
    if (i->op > OP_LEAVE)
      continue;
    if (i->op == OP_LEAVE && i->i && f->ins[i->i - 1].op == OP_NOP)
      i->op = OP_NOP;
    // The block no longer needs to know its parent. Count its triples there.
    else if (i->op == OP_ENTER)
      i->i = 0;
    else if (i->op == OP_FN && i->i > 1)
      f->ins[i->i - 2].i += 3;
  }
  if (!p->hoist)
    return;
  Ins *sorted = resize(p, NULL, sizeof(Ins) * f->count);
  int front = prologue, body_start = prologue + p->hoist - p->inner;
  memcpy(sorted, f->ins, sizeof(Ins) * prologue);
  for (int pc = 0; pc < prologue; pc++)
    f->ins[pc].line = pc;
  for (int pc = prologue; pc < f->count;) {
    Ins *i = f->ins + pc;
    int target = body_start;
    if ((i->op == OP_FN || i->op == OP_UNDEF) && i->i) {
      int *next = i->i > 1 ? &f->ins[i->i - 2].i : &front;
      i->i = 0;
      memcpy(sorted + *next, i, 3 * sizeof(Ins));
      *next += 3;
      pc += 3;
    } else {
      sorted[body_start++] = *i;
      pc++;
      if (i->op == OP_ENTER) {
        int room = i->i;
        i->i = body_start; // where the next of its triples goes
        body_start += room;
      }
    }
    // After copying the original line, reuse this field as a relocation table.
    i->line = target;
  }
  for (int i = 0; i < f->count; i++) {
    Ins *ins = sorted + i;
    if (((ins->op >= OP_JUMP && ins->op <= OP_TRY) || ins->op == OP_PRESENT) &&
        ins->i < f->count)
      ins->i = f->ins[ins->i].line;
  }
  mem(p->c, f->ins, 0);
  f->ins = sorted;
  f->cap = f->count;
}
// The last instruction, to use another way or later.
static Ins take(Parser *p) {
  Ins ins = *last(p);
  release(p->c, ins.literal);
  p->code->count--;
  return ins;
}
// Fill one place with the value that n instructions push, or that is on the
// stack already if there are none. The place is a new variable for the kinds of
// a declaration, and for kind -1 anything that can be assigned to.
static bool element(Parser *p, int kind, const Ins *fetch, int n, bool rest,
                    Symbol **symbol);
static Code *new_code(Parser *p, Role role) {
  Code *f = resize(p, NULL, sizeof *f);
  *f = (Code){.role = role, .strict = p->strict, .owner = p->root};
  p->functions++;
  return f;
}
// What is known of the function around the one to compile.
typedef struct {
  Code *code;
  Loop *loop;
  Finally *finally;
  Symbol *symbols, *vars;
  int scope, tries, hoist, inner;
  Signature current;
  bool returned, method, making;
} Outer;
static Outer open_code(Parser *p, Code *f) {
  Outer outer = {.code = p->code,
                 .loop = p->loop,
                 .finally = p->finally,
                 .symbols = p->symbols,
                 .vars = p->vars,
                 .scope = p->scope,
                 .tries = p->tries,
                 .hoist = p->hoist,
                 .inner = p->inner,
                 .current = p->current,
                 .returned = p->returned,
                 .method = p->method,
                 .making = p->making};
  p->code = f;
  p->loop = NULL;
  p->finally = NULL;
  p->scope = p->tries = p->hoist = p->inner = 0;
  p->returned = false;
  if (f->role != ARROW) {
    p->method = f->role != FUNCTION;
    p->making = f->role == SUBCLASS;
  }
  return outer;
}
static void close_code(Parser *p, const Outer *outer) {
  drop_symbols(&p->vars, outer->vars); // which hide parameters of the same name
  drop_symbols(&p->symbols, outer->symbols);
  p->code = outer->code;
  p->loop = outer->loop;
  p->finally = outer->finally;
  p->scope = outer->scope;
  p->tries = outer->tries;
  p->hoist = outer->hoist;
  p->inner = outer->inner;
  p->current = outer->current;
  p->returned = outer->returned;
  p->method = outer->method;
  p->making = outer->making;
}
static Signature function(Parser *p, const char *start, Obj *name, Role role,
                          Obj *single) {
  Signature sig = {0};
  Symbol **param = &sig.params;
  op(p, OP_FN);
  Code *f = last(p)->fn = new_code(p, role);
  f->name = name ? hold(name) : NULL;
  Outer outer = open_code(p, f);
  Symbol *recursive = name ? bind_type(p, name, TY_ANY, OWN_NAME) : NULL;
  if (!single && role != BLOCK)
    expect(p, "(");
  int closures = p->functions;
  if (role != BLOCK && (single || !eat(p, ")"))) {
    int cap = 4;
    f->params = resize(p, NULL, sizeof(Obj *) * cap);
    // Leading names are bound on entry. From the first parameter that needs
    // more, code at the start of the function binds them.
    bool simple = true, optional = false;
    do {
      if (f->argc == cap) {
        cap *= 2;
        f->params = resize(p, f->params, sizeof(Obj *) * cap);
      }
      Token at = p->t;
      if (simple && (single || p->t.kind == ID)) {
        Obj *arg = single ? single : id(p);
        bool typed = !single && is(p, ":");
        Type type = single ? TY_ANY : annotation(p, false);
        simple = single || !is(p, "=");
        if (simple) {
          f->params[f->argc++] = hold(arg);
          *param = bind_type(p, arg, type, PARAM);
          (*param)->annotated = typed;
        } else
          p->t = at;
      } else
        simple = false;
      if (!simple) {
        sig.rest = eat(p, "...");
        Ins fetch = {.op = sig.rest ? OP_REST : OP_ARG, .i = sig.count};
        optional |= element(p, PARAM, &fetch, 1, sig.rest, param) || sig.rest;
        if (sig.rest && !is(p, ")"))
          error(p, "rest parameter is not last");
      }
      sig.typed |= (*param)->annotated;
      param = &(*param)->next_param;
      sig.count++;
      sig.required += !optional;
    } while (!single && eat(p, ",") && !is(p, ")"));
    if (!single)
      expect(p, ")");
    for (Symbol *s = p->symbols; s && s->owner == f; s = s->prev) {
      if (!s->outer || s->outer->owner != f || s->outer->kind != PARAM)
        continue;
      if (!simple || role != FUNCTION || p->strict || !p->c->compat)
        repeated(p, s->name);
    }
  }
  f->arity = sig.required;
  // A function among the parameters must not see what the body declares.
  f->split = closures != p->functions;
  if (f->count)
    emit(p, OP_BODY, f->split, NULL);
  int prologue = f->count;
  sig.typed |= !single && is(p, ":");
  sig.result = single ? TY_ANY : annotation(p, true);

  if (recursive)
    recursive->signature = sig;
  p->current = sig;
  if (role == ARROW)
    expect(p, "=>");
  if (role == ARROW && !is(p, "{")) {
    expr(p, 2);
    check_type(p, sig.result, p->value);
    op(p, OP_RETURN);
  } else {
    body(p);
    if (!p->returned)
      check_type(p, sig.result, TY_UNDEFINED);
  }
  f->source = start;
  f->length = (int)(p->t.previous - start);
  f->names =
      scope_names(p, p->symbols, PARAMETERS | (prologue ? 0 : VARIABLES));
  if (prologue) {
    Obj **names = scope_names(p, p->symbols, VARIABLES);
    f->ins[prologue - 1].names = names;
    if (!names && !f->split)
      f->ins[prologue - 1].op = OP_NOP;
  }
  hoist_declarations(p, prologue);
  if (role == ARROW) {
    outer.code->needs_arguments |= f->needs_arguments;
    outer.code->needs_home |= f->needs_home;
  }
  close_code(p, &outer);
  return sig;
}
static int arrow_params(Parser *p) {
  bool annotated = false;
  int patterns = p->patterns;
  advance(p);
  while (!is(p, ")")) {
    eat(p, "...");
    if (p->t.kind == ID)
      advance(p);
    else {
      skip_group(p);
      p->patterns += is(p, "=");
    }
    if (eat(p, ":")) {
      if (p->t.kind != ID)
        return 0;
      annotated = true;
      advance(p);
    }
    if (eat(p, "="))
      skip_until(p, ")", true);
    if (!is(p, ")"))
      expect(p, ",");
  }
  advance(p);
  // In cond ? (x) : y => y the colon belongs to the conditional.
  if ((annotated || !p->conditional) && eat(p, ":") && p->t.kind == ID)
    advance(p);
  if (is(p, "=>"))
    return 1;
  if (patterns == p->patterns)
    p->plain = p->t.start;
  return 0;
}
// Whether the literal ahead is a pattern that something is assigned to. Most
// are not, which tends to show in their first element.
static int assigned(Parser *p) {
  int patterns = p->patterns;
  bool object = is(p, "{"), literal = false;
  const char *end = object ? "}" : "]";
  enter(p);
  advance(p);
  while (!literal && !is(p, end)) {
    if (object && !is(p, "...")) {
      if (is(p, "["))
        skip_group(p);
      else
        advance(p);
      // Anything else after the key makes it a method or an accessor.
      literal = !is(p, ":") && !is(p, "=") && !is(p, ",") && !is(p, end);
      if (literal)
        break;
      eat(p, ":");
    }
    bool constant = p->t.kind == NUMBER || p->t.kind == STRING ||
                    is(p, "true") || is(p, "false") || is(p, "null");
    if (eat(p, "function")) {
      if (p->t.kind == ID)
        advance(p);
      skip_group(p);
      skip_group(p);
      constant = true;
    } else if (constant)
      advance(p);
    literal = constant && (is(p, ",") || is(p, end));
    skip_until(p, end, true);
    eat(p, ",");
  }
  if (!literal) {
    advance(p);
    if (is(p, "="))
      return 1;
  }
  if (patterns == p->patterns)
    p->plain = p->t.start;
  return 0;
}
static void check_arity(Parser *p, Signature sig, int count) {
  if (!sig.typed || count < 0)
    return;
  int expected = count < sig.required ? sig.required : sig.count;
  if (count < sig.required || (count > sig.count && !sig.rest)) {
    fail(p->c, "TypeError", "%s:%d: expected %d arguments, got %d", p->file,
         p->t.line, expected, count);
    longjmp(*p->fail, 1);
  }
}
// Give the number of arguments, or -1 if they are in an array.
static int arguments(Parser *p, Signature sig) {
  Symbol *arg = sig.params;
  int n = 0;
  bool spread = false;
  expect(p, "(");
  while (!is(p, ")")) {
    bool several = eat(p, "...");
    if (several && !spread) {
      emit(p, OP_GATHER, n, NULL);
      spread = true;
      arg = NULL;
    }
    expr(p, 2);
    if (spread)
      op(p, several ? OP_SPREAD : OP_APPEND);
    if (arg) {
      if (!sig.rest || arg->next_param)
        check_type(p, arg->type, p->value);
      arg = arg->next_param;
    }
    n++;
    if (!eat(p, ","))
      break;
  }
  expect(p, ")");
  return spread ? -1 : n;
}
// A lone function or class expression takes the name of what it is assigned to.
static Code *nameless(Parser *p, int before) {
  Code *f = NULL;
  int end = p->code->count;
  if (end == before + 1 && last(p)->op == OP_FN)
    f = last(p)->fn;
  else if (p->anonymous.in == p->code && p->anonymous.start == before &&
           p->anonymous.end == end)
    f = p->anonymous.class;
  return f && !f->name ? f : NULL;
}
// The same if only running it tells the name. A class gets it before its static
// members run.
static bool nameless_yet(Parser *p, int before) {
  Code *f = nameless(p, before);
  if (f && f == p->anonymous.class && p->anonymous.naming >= 0)
    p->code->ins[p->anonymous.naming].op = OP_NAME;
  return f;
}
static void name_function(Parser *p, int before, Obj *name) {
  Code *f = nameless(p, before);
  if (f)
    f->name = hold(name);
}
// Push the key of a property, and give the name if it was one.
static Obj *property_key(Parser *p, bool *constant) {
  Obj *name = NULL;
  int before = p->code->count;
  if (eat(p, "[")) {
    expr(p, 1);
    expect(p, "]");
  } else if (p->t.kind == STRING)
    literal(p);
  else if (p->t.kind == NUMBER) {
    const char *digits = p->t.start;
    V text = number_string(p->c, number(p, &digits), 10);
    if (text.tag != STR)
      longjmp(*p->fail, 1);
    emit(p, OP_STR, (int)text.o->len, copy(p, text.o->str, text.o->len));
    advance(p);
  } else {
    name = id(p);
    emit_key(p, name);
  }
  constant_key(p);
  *constant = p->code->count == before + 1 && last(p)->op == OP_STR;
  return name;
}
// Skip a word before the name of a method, unless it is the name itself.
static bool modifier(Parser *p, const char *word) {
  Token at = p->t;
  if (!eat(p, word))
    return false;
  if (p->t.kind != PUNCT || is(p, "[") || is(p, "{"))
    return true;
  p->t = at;
  return false;
}
static int access(Parser *p) {
  return modifier(p, "get") ? GETTER : modifier(p, "set") ? SETTER : 0;
}
// The function on top finds super above the object that is i below it.
static void find_home(Parser *p, int i) {
  if (last(p)->fn->needs_home)
    emit(p, OP_HOME, i, NULL);
}
// Compile a method for the key on the stack, or an accessor, as the flags say.
// Report whether it still needs a name.
static bool method(Parser *p, const char *start, int flags, bool constant) {
  int access = flags & (GETTER | SETTER);
  Ins *key = last(p);
  Obj *name = constant ? key->literal : NULL;
  if (constant && access) {
    size_t n = name ? name->len : (size_t)key->i;
    char *full = copy(p, NULL, n + 4);
    memcpy(full, access == SETTER ? "set " : "get ", 4);
    memcpy(full + 4, name ? name->str : key->s, n);
    name = share(p, full, n + 4);
  }
  Signature sig = function(p, start, NULL, METHOD, NULL);
  if (access && (sig.count != (access == SETTER) || sig.rest))
    error(p, access == SETTER ? "a setter takes one parameter"
                              : "a getter takes no parameters");
  last(p)->fn->name = name ? hold(name) : NULL;
  find_home(p, flags & STATIC ? 3 : 2);
  return !name;
}
static void property(Parser *p) {
  Token at = p->t;
  bool constant;
  int kind = access(p);
  Obj *name = property_key(p, &constant);
  if (kind) {
    method(p, at.start, kind, constant);
    emit(p, OP_ACCESSOR, kind == SETTER, NULL);
    return;
  }
  if (is(p, "(")) {
    bool unnamed = method(p, at.start, 0, constant);
    emit(p, OP_FIELD, unnamed, NULL);
    return;
  }
  int before = p->code->count;
  Obj *key = constant ? last(p)->literal : NULL;
  bool proto =
      is(p, ":") && *at.start != '[' && key && !strcmp(key->str, "__proto__");
  if (proto) {
    take(p);
    before--;
  }
  if (eat(p, ":"))
    expr(p, 2);
  else if (name)
    emit_name(p, OP_LOAD, 0, name);
  else
    error(p, "expected property value");
  if (key)
    name_function(p, before, key);
  bool unnamed = !proto && nameless_yet(p, before);
  emit(p, proto ? OP_PROTO : OP_FIELD, unnamed, NULL);
}
static void collection(Parser *p, bool arr) {
  advance(p);
  op(p, arr ? OP_ARRAY : OP_OBJ);
  const char *end = arr ? "]" : "}";
  while (!eat(p, end)) {
    if (arr && is(p, ","))
      emit(p, OP_APPEND, 1, NULL);
    else if (eat(p, "...")) {
      expr(p, 2);
      op(p, arr ? OP_SPREAD : OP_COPY);
    } else if (arr) {
      expr(p, 2);
      op(p, OP_APPEND);
    } else
      property(p);
    if (!eat(p, ",")) {
      expect(p, end);
      break;
    }
  }
}
// Push a private name that a class declares here or around here, perhaps later.
static void private_name(Parser *p) {
  Obj *name = share(p, p->t.start, p->t.next - p->t.start);
  if (!p->strict)
    error(p, "private name outside a class");
  if (!name->symbol) {
    Symbol *s = resize(p, NULL, sizeof *s);
    *s = (Symbol){.prev = p->wanted,
                  .allocated = p->allocated,
                  .name = name,
                  .position = p->t.line};
    p->allocated = p->wanted = s;
  }
  emit_name(p, OP_LOAD, 0, name);
  advance(p);
}
// A getter and a setter can share a name if both are static or neither is.
static void declare_private(Parser *p, int access) {
  Obj *name = share(p, p->t.start, p->t.next - p->t.start);
  if (!strcmp(name->str, "#constructor"))
    error(p, "private name #constructor");
  Symbol *s = name->symbol;
  if (s && s->owner == p->code && s->scope == p->scope) {
    int pair = GETTER | SETTER;
    if (!(access & pair) || !(s->access & pair) || (s->access ^ access) != pair)
      repeated(p, name);
    s->access |= access;
    return;
  }
  bind_type(p, name, TY_ANY, PRIVATE_NAME)->access = access;
}
// Forget the names wanted since then that are declared by now. Report the rest
// if there is no class left to declare them.
static void settle_wanted(Parser *p, Symbol *before, bool inside) {
  for (Symbol **s = &p->wanted; *s != before;)
    if ((*s)->name->symbol)
      *s = (*s)->prev;
    else
      s = &(*s)->prev;
  if (inside || !p->wanted)
    return;
  char text[128];
  snprintf(text, sizeof text,
           "Private field '%s' must be declared in an enclosing class",
           p->wanted->name->str);
  p->t.line = p->wanted->position;
  error(p, text);
}
// The instructions of a class that hold its functions. Those for its fields
// come with the first field.
typedef struct {
  int class, init, statics;
} Class;
// Go on with the function that sets the fields. It has their object on the
// stack.
static Outer open_fields(Parser *p, const Class *k, bool fixed) {
  Ins *in = &p->code->ins[fixed ? k->statics : k->init];
  if (!in->fn) {
    in->fn = new_code(p, METHOD);
    in->op = fixed ? OP_FN : OP_INIT;
  }
  Outer outer = open_code(p, in->fn);
  if (!p->code->count)
    op(p, OP_THIS);
  return outer;
}
// Compile a field with the key on the stack.
static void field(Parser *p, const Class *k, int flags, bool constant) {
  Obj *key = constant ? last(p)->literal : NULL;
  if (!constant) { // find the key now and keep it as a variable
    char text[16];
    size_t n = (size_t)snprintf(text, sizeof text, ".%d", p->code->count);
    key = share(p, text, n);
    op(p, OP_TEXT);
    define_name(p, CONST, key);
  }
  Outer outer = open_fields(p, k, flags & STATIC);
  if (constant) {
    op(p, OP_NOP);
    *last(p) = outer.code->ins[--outer.code->count];
  } else
    emit_name(p, OP_LOAD, 0, key);
  int before = p->code->count;
  if (eat(p, "="))
    expr(p, 2);
  else
    op(p, OP_UNDEF);
  if (p->code->needs_arguments)
    error(p, "arguments in the field of a class");
  if (constant && key)
    name_function(p, before, key);
  flags = FIELD | (flags & HIDDEN) | (nameless_yet(p, before) ? NAMED : 0);
  emit(p, OP_MEMBER, flags, NULL);
  close_code(p, &outer);
  semi(p);
}
static void static_block(Parser *p, const Class *k) {
  Outer outer = open_fields(p, k, true);
  op(p, OP_DUP);
  function(p, p->t.start, NULL, BLOCK, NULL);
  if (last(p)->fn->needs_arguments)
    error(p, "arguments in the static block of a class");
  find_home(p, 1);
  op(p, OP_CALL);
  op(p, OP_POP);
  close_code(p, &outer);
}
static void member(Parser *p, const Class *k) {
  bool fixed = modifier(p, "static");
  if (fixed && is(p, "{")) {
    static_block(p, k);
    return;
  }
  Token at = p->t;
  int kind = access(p) | (fixed ? STATIC : 0);
  bool constant = true, computed = is(p, "[");
  if (p->t.kind == PRIVATE_ID) {
    declare_private(p, kind);
    private_name(p);
    kind |= HIDDEN;
  } else
    property_key(p, &constant);
  bool accessor = kind & (GETTER | SETTER);
  Obj *name = constant && !computed ? last(p)->literal : NULL;
  bool field_only = !accessor && !is(p, "(");
  if (fixed && name && !strcmp(name->str, "prototype"))
    error(p, "a class has its own prototype");
  if (name && !strcmp(name->str, "constructor") && (!fixed || field_only)) {
    if (accessor || field_only)
      error(p, "a constructor is no accessor or field");
    if (p->code->ins[k->class].fn)
      error(p, "a class has only one constructor");
    take(p);
    Role role = p->code->ins[k->class].i ? SUBCLASS : CLASS;
    function(p, at.start, NULL, role, NULL);
    p->code->ins[k->class].fn = take(p).fn;
    return;
  }
  if (field_only) {
    field(p, k, kind, constant);
    return;
  }
  if (kind & HIDDEN && !fixed) { // the objects get it with the fields
    Outer outer = open_fields(p, k, false);
    close_code(p, &outer);
  }
  method(p, at.start, kind, constant);
  emit(p, OP_MEMBER, kind, NULL);
}
static void default_constructor(Parser *p, const Class *k, bool subclass) {
  Code *outer = p->code, *f = new_code(p, subclass ? SUBCLASS : CLASS);
  p->code = outer->ins[k->class].fn = f;
  if (subclass) {
    op(p, OP_REST);
    emit(p, OP_SUPER, -1, NULL);
    op(p, OP_POP);
  }
  p->code = outer;
}
// Push a class. The name it has for itself is a constant of its own.
static void class(Parser *p, const char *start, Obj *name) {
  bool strict = p->strict;
  int before = p->code->count;
  p->strict = true;
  enter(p);
  scope(p);
  if (name)
    bind_type(p, name, TY_ANY, CONST)->unset = true;
  bool subclass = eat(p, "extends");
  if (subclass)
    expr(p, 15);
  Symbol *wanted = p->wanted;
  scope(p); // of its private names, which what it extends cannot see
  int privates = op(p, OP_NOP);
  Class k = {.class = emit(p, OP_CLASS, subclass, NULL)};
  k.init = op(p, OP_NOP);
  k.statics = op(p, OP_NOP);
  expect(p, "{");
  while (!eat(p, "}"))
    if (!eat(p, ";"))
      member(p, &k);
  if (!p->code->ins[k.class].fn)
    default_constructor(p, &k, subclass);
  Code *f = p->code->ins[k.class].fn;
  f->source = start;
  f->length = (int)(p->t.previous - start);
  Code *fields[] = {p->code->ins[k.init].fn, p->code->ins[k.statics].fn};
  for (int i = 0; i < 2; i++)
    if (fields[i]) {
      Outer outer = open_code(p, fields[i]);
      hoist_declarations(p, 0);
      close_code(p, &outer);
    }
  op(p, OP_POP);
  if (fields[1]) { // make it where it finds the private names
    op(p, OP_FN);
    last(p)->fn = fields[1];
    p->code->ins[k.statics].op = OP_NOP;
    p->code->ins[k.statics].fn = NULL;
    op(p, OP_SWAP);
  }
  settle_wanted(p, wanted, strict);
  Obj **names = scope_names(p, p->symbols, PRIVATES);
  if (names) {
    p->code->ins[privates].op = OP_PRIVATE;
    p->code->ins[privates].names = names;
    p->code->ins[p->scope - 1].op = OP_ENTER;
  }
  leave(p);
  if (name) {
    f->name = hold(name);
    p->code->ins[p->scope - 1].op = OP_ENTER;
    emit_name(p, OP_DEF, CONST, name);
  }
  p->anonymous.naming = -1;
  if (fields[1]) { // call it with the class, which stays on the stack
    p->anonymous.naming = op(p, OP_NOP);
    op(p, OP_SWAP);
    if (fields[1]->needs_home)
      emit(p, OP_HOME, 1, NULL);
    op(p, OP_DUP2);
    op(p, OP_CALL);
    op(p, OP_POP);
    op(p, OP_POP);
  }
  p->strict = strict;
  leave(p);
  p->depth--;
  p->anonymous.in = p->code;
  p->anonymous.class = f;
  p->anonymous.start = before;
  p->anonymous.end = p->code->count;
}
static Ins reference(Parser *p, Op ref) {
  if (ref != OP_GET && ref != OP_LOAD)
    error(p, "invalid assignment target");
  return take(p);
}
// Inference informs reads. Only annotations constrain writes, leaving
// untyped JavaScript errors (including writes to const) to the VM.
static Type write_type(Ins target) {
  Symbol *s = target.op == OP_LOAD ? target.literal->symbol : NULL;
  return s ? s->type : TY_ANY;
}
static void emit_update(Parser *p, Ins target, int amount) {
  if (target.op == OP_LOAD)
    emit_name(p, OP_UPDATE, amount, target.literal);
  else {
    emit(p, OP_UPDATE, amount, NULL);
    last(p)->n = target.i;
  }
}
static void update(Parser *p, Op ref, int amount) {
  Ins ins = reference(p, ref);
  check_type(p, TY_NUMBER, write_type(ins));
  emit_update(p, ins, amount);
  advance(p);
}
static void emit_this(Parser *p) {
  if (p->making)
    emit_name(p, OP_LOAD, 0, key_name(p->c->self));
  else
    op(p, OP_THIS);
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
    check_type(p, TY_NUMBER, write_type(ins));
    p->value = TY_NUMBER;
    emit_update(p, ins, delta);
    return ref;
  }
  if (eat(p, "delete")) {
    Op target = expr(p, 15);
    if (target != OP_GET && target != OP_CHAIN)
      error(p, "delete requires property");
    if (last(p)->i == PRIVATE)
      error(p, "private names cannot be deleted");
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
  int first = p->code->count, chain = -1, how = 0;
  bool arrow = false; // nothing can follow the body of one
  const char *start = p->t.start;
  if (is(p, "(") && p->t.start >= p->plain && ahead(p, arrow_params)) {
    callee = function(p, start, NULL, ARROW, NULL);
    value = TY_FUNCTION;
    arrow = true;
  } else if (eat(p, "(")) {
    ref = expr(p, 1);
    ref = ref == OP_FN ? OP_POP : ref;
    value = p->value;
    callee = p->callee;
    expect(p, ")");
  } else if (is(p, "[") || is(p, "{")) {
    collection(p, is(p, "["));
    value = TY_OBJECT;
  } else if (eat(p, "function")) {
    Obj *name = p->t.kind == ID ? id(p) : NULL;
    callee = function(p, start, name, FUNCTION, NULL);
    value = TY_FUNCTION;
    last(p)->fn->needs_name = name != NULL;
  } else if (eat(p, "class")) {
    class(p, start, p->t.kind == ID && !is(p, "extends") ? id(p) : NULL);
    value = TY_FUNCTION;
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
    emit_this(p);
  else if (eat(p, "super")) {
    if (is(p, "(")) {
      if (!p->making || construct)
        error(p, "super() is only for the constructor of a subclass");
      int n = arguments(p, callee);
      emit(p, OP_SUPER, n, NULL);
    } else {
      if (!p->method || (!is(p, ".") && !is(p, "[")))
        error(p, "super is only for what a method inherits");
      p->code->needs_home = true;
      emit_this(p);
      how = ABOVE;
    }
  } else if (eat(p, "null")) {
    value = TY_NULL;
    op(p, OP_NULL);
  } else if (eat(p, "undefined")) {
    value = TY_UNDEFINED;
    op(p, OP_UNDEF);
  } else {
    Obj *name = id(p);
    if (is(p, "=>")) {
      callee = function(p, start, NULL, ARROW, name);
      value = TY_FUNCTION;
      arrow = true;
    } else {
      Symbol *binding = name->symbol;
      if (binding) {
        value = binding->type ? binding->type : binding->inferred;
        callee = binding->signature;
      }
      emit_name(p, OP_LOAD, 0, name);
      ref = OP_LOAD;
    }
  }
  if (arrow && construct)
    error(p, "new before an arrow function");
  while (!arrow) {
    if (construct && is(p, "?."))
      error(p, "new with ?.");
    bool optional = eat(p, "?.");
    if (optional && !is(p, "("))
      chain = emit(p, OP_CHAIN, chain, NULL);
    if (optional ? p->t.kind == ID || p->t.kind == PRIVATE_ID : eat(p, ".")) {
      if (p->t.kind == PRIVATE_ID && !how) {
        private_name(p);
        how = PRIVATE;
      } else
        emit_key(p, id(p));
      emit(p, OP_GET, how, NULL);
      how = 0;
      ref = OP_GET;
    } else if (eat(p, "[")) {
      expr(p, 1);
      expect(p, "]");
      constant_key(p);
      emit(p, OP_GET, how, NULL);
      how = 0;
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
  if (!arrow && !p->t.newline && (is(p, "++") || is(p, "--"))) {
    value = TY_NUMBER;
    update(p, ref, is(p, "++") ? 2 : -2);
    ref = OP_POP;
  }
  p->value = value;
  p->callee = callee;
  return arrow ? OP_FN : ref;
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
  // Most expressions end here, before something that is no operator.
  if (strchr(")]};:", *p->t.start) || len > 10 ||
      (p->t.kind == ID && *p->t.start != 'i'))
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
  Op ref = OP_POP;
  if (min <= 2 && (is(p, "[") || is(p, "{")) && p->t.start >= p->plain &&
      ahead(p, assigned)) {
    Token at = p->t;
    skip_group(p);
    advance(p);
    expr(p, 2);
    Token after = p->t;
    p->t = at;
    pattern(p, -1);
    p->t = after;
    p->value = TY_ANY;
    p->callee = (Signature){0};
  } else if (p->t.kind == PRIVATE_ID && min <= 10) {
    private_name(p);
    expect(p, "in");
    expr(p, 11);
    emit(p, OP_IN, 1, NULL);
    p->value = TY_BOOLEAN;
    p->callee = (Signature){0};
  } else
    ref = primary(p);
  bool coalesced = false, combined = false;
  for (;;) {
    int prec = precedence(p);
    if (prec < min || (ref == OP_FN && prec > 1)) // but a comma ends an arrow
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
          emit(p, OP_GET, target.i, NULL);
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
      check_type(p, write_type(target), p->value);
      if (ref == OP_GET)
        emit(p, OP_SET, target.i, NULL);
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
    return VAR;
  if (eat(p, "const"))
    return CONST;
  if (eat(p, "let"))
    return LET;
  return ASSIGNED;
}
static void define_name(Parser *p, int kind, Obj *name) {
  if (kind > VAR_IF_MISSING)
    kind = LET;
  if (p->scope && (kind == LET || kind == CONST))
    p->code->ins[p->scope - 1].op = OP_ENTER;
  emit_name(p, kind == ASSIGNED ? OP_STORE : OP_DEF, kind, name);
  op(p, OP_POP);
}
static void predeclare(Parser *p, Obj *name) {
  emit(p, OP_UNDEF, 1, NULL);
  define_name(p, VAR_IF_MISSING, name);
  p->hoist += 3;
}
// A var that has the name of a caught error next to it sets that instead.
static int assigned_kind(int kind, Obj *name) {
  return kind == VAR && name->symbol->kind == CAUGHT ? ASSIGNED : kind;
}
// Take apart the value on the stack, which stays there or, in a declaration,
// is left as anything.
static void pattern(Parser *p, int kind) {
  enter(p);
  Token at = p->t;
  bool arr = is(p, "["), rest = skip_group(p);
  p->t = at;
  p->plain = at.start;
  const char *end = arr ? "]" : "}";
  if (arr && kind < 0)
    op(p, OP_DUP);
  op(p, arr ? OP_ITEMS : OP_FIELDS);
  advance(p);
  int keys = 0; // kept on the stack for a rest that leaves them out
  for (int i = 0; !eat(p, end); i++) {
    if (arr && eat(p, ","))
      continue;
    bool others = eat(p, "...");
    if (arr) {
      Ins fetch[] = {{.op = OP_PICK}, {.op = OP_NUM, .n = i}, {.op = OP_GET}};
      if (others)
        fetch[1] = (Ins){.op = OP_TAIL, .i = i};
      element(p, kind, fetch, others ? 2 : 3, others, NULL);
    } else if (others) {
      if (is(p, "[") || is(p, "{"))
        error(p, "expected a name after ...");
      Ins fetch[] = {{.op = OP_OBJ},
                     {.op = OP_PICK, .i = keys + 1},
                     {.op = OP_COPY, .i = keys}};
      element(p, kind, fetch, 3, true, NULL);
    } else {
      Token name = p->t;
      bool constant;
      bool named = property_key(p, &constant) != NULL;
      if (!eat(p, ":")) {
        if (!named || (!is(p, ",") && !is(p, "=") && !is(p, "}")))
          error(p, "expected : in pattern");
        p->t = name;
      }
      Ins fetch[] = {{.op = OP_PICK}, {.op = OP_PICK, .i = 1}, {.op = OP_GET}};
      bool inlined = constant && !rest;
      if (inlined)
        fetch[1] = take(p);
      else {
        if (!constant)
          op(p, OP_TEXT);
        keys++;
      }
      fetch[0].i = keys;
      element(p, kind, fetch, 3, false, NULL);
      if (!inlined && !rest) {
        op(p, OP_POP);
        keys--;
      }
    }
    if (others || !eat(p, ",")) {
      expect(p, end);
      break;
    }
  }
  while (keys--)
    op(p, OP_POP);
  if (arr && kind < 0)
    op(p, OP_POP);
  p->depth--;
}
static bool element(Parser *p, int kind, const Ins *fetch, int n, bool rest,
                    Symbol **symbol) {
  Token at = p->t;
  Ins target = {.op = OP_NOP};
  Obj *name = NULL;
  bool nested = is(p, "[") || is(p, "{");
  if (nested) {
    skip_group(p);
    nested = kind >= 0 || (!is(p, ".") && !is(p, "[") && !is(p, "("));
  }
  if (!nested) {
    p->t = at;
    if (kind >= 0)
      name = id(p);
    else {
      target = reference(p, expr(p, 15));
      if (target.op == OP_LOAD)
        name = target.literal;
    }
  }
  bool annotated = symbol && is(p, ":");
  Type type = symbol ? annotation(p, false) : TY_ANY;
  // The object and key to assign to are now above what the value comes from.
  int above = target.op == OP_GET ? 2 : 0;
  for (int i = 0; i < n; i++) {
    op(p, OP_NOP);
    Ins *ins = last(p);
    int line = ins->line;
    *ins = fetch[i];
    ins->line = line;
    if (ins->literal)
      hold(ins->literal);
    if (ins->op == OP_PICK)
      ins->i += above;
    if (ins->op == OP_COPY)
      ins->n = above;
  }
  if (!n && above)
    emit(p, OP_PICK, above, NULL);
  bool optional = !rest && eat(p, "=");
  if (optional) {
    int given = op(p, OP_DEFAULT), before = p->code->count;
    expr(p, 2);
    if (name)
      name_function(p, before, name);
    check_type(p, type, p->value);
    patch(p, given);
  }
  if (kind >= 0 && (name || symbol)) {
    Symbol *s = bind_type(p, name, type, kind);
    s->annotated = annotated;
    s->unset = name && kind != VAR && kind != CAUGHT;
    if (symbol)
      *symbol = s;
  }
  if (nested) {
    Token after = p->t;
    p->t = at;
    pattern(p, kind);
    op(p, OP_POP);
    p->t = after;
  } else if (name) {
    if (kind == VAR)
      predeclare(p, name);
    define_name(p, assigned_kind(kind, name), name);
  } else {
    emit(p, OP_SET, target.i, NULL);
    op(p, OP_POP);
    if (!n)
      op(p, OP_POP);
  }
  return optional;
}
static void bindings(Parser *p, int kind) {
  do {
    if (is(p, "[") || is(p, "{")) {
      Token at = p->t;
      skip_group(p);
      annotation(p, false);
      expect(p, "=");
      expr(p, 2);
      Token after = p->t;
      p->t = at;
      element(p, kind, NULL, 0, true, NULL);
      p->t = after;
      continue;
    }
    Obj *name = id(p);
    bool infer = kind == CONST && !is(p, ":");
    Type type = annotation(p, false);
    Symbol *binding = bind_type(p, name, type, kind);
    binding->unset = kind != VAR;
    if (kind == VAR)
      predeclare(p, name);
    if (eat(p, "=")) {
      int before = p->code->count;
      expr(p, 2);
      name_function(p, before, name);
      check_type(p, type, p->value);
      if (infer)
        binding->inferred = p->value;
      binding->signature = p->callee;
      define_name(p, assigned_kind(kind, name), name);
    } else if (kind == CONST)
      error(p, "missing initializer");
    else if (kind != VAR) {
      op(p, OP_UNDEF);
      define_name(p, kind, name);
    }
  } while (eat(p, ","));
}
static void scope(Parser *p) {
  // One-based instruction indices link each scope to its parent.
  p->scope = emit(p, OP_NOP, p->scope, NULL) + 1;
}
static void leave(Parser *p) {
  Obj **names = scope_names(p, p->symbols, PARAMETERS | VARIABLES);
  if (names)
    p->code->ins[p->scope - 1].names = names;
  Symbol *outer = p->symbols;
  while (outer && outer->owner == p->code && outer->scope == p->scope)
    outer = outer->prev;
  drop_symbols(&p->symbols, outer);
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
// A single statement after a condition, a loop or a label.
static void check_single(Parser *p) {
  if (is(p, "class") || (p->strict && is(p, "function")))
    error(p, "a declaration needs a block here");
}
static void loop_body(Parser *p, int next, bool post) {
  Loop loop = open_loop(p, LOOP);
  p->loop = &loop;
  check_single(p);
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
static void for_each(Parser *p, int kind, Token head, bool values) {
  Obj *items = share(p, ".items", 6), *index = share(p, ".index", 6);
  expr(p, 1);
  expect(p, ")");
  op(p, values ? OP_ITEMS : OP_KEYS);
  define_name(p, LET, items);
  op(p, OP_NUM);
  last(p)->n = 0;
  define_name(p, LET, index);
  bool lexical = kind == LET || kind == CONST;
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
  if (lexical) {
    scope(p);
    p->code->ins[p->scope - 1].op = OP_ENTER; // even for a pattern of no names
  }
  Token after = p->t;
  p->t = head;
  bool simple = p->t.kind == ID;
  element(p, kind, NULL, 0, true, NULL);
  p->t = after;
  loop_body(p, next, false);
  if (lexical) {
    int turn = p->scope - 1;
    leave(p); // break
    // What the loop goes over cannot use the names that it sets. A single
    // name is set at once in each turn.
    p->code->ins[p->scope - 1].names = p->code->ins[turn].names;
    if (simple)
      p->code->ins[turn].names = NULL;
  }

  patch(p, done);
}
// Move past what a loop assigns to, if it is one over an object or array.
static int each_head(Parser *p) {
  if (p->t.kind == ID)
    advance(p);
  else
    skip_group(p);
  while (is(p, ".") || is(p, "[") || is(p, "(")) {
    if (eat(p, "."))
      advance(p);
    else
      skip_group(p);
  }
  return is(p, "of") || is(p, "in");
}
static void for_loop(Parser *p) {
  expect(p, "(");
  scope(p);
  int kind = declaration(p);
  int before_init = p->functions;
  if (ahead(p, each_head)) {
    Token head = p->t;
    each_head(p);
    bool values = is(p, "of");
    advance(p);
    for_each(p, kind, head, values);
    leave(p);
    return;
  }
  if (kind >= 0)
    bindings(p, kind);
  else if (!is(p, ";")) {
    expr(p, 1);
    op(p, OP_POP);
  }
  expect(p, ";");
  // Initializer closures keep the original bindings, before the first test.
  if (kind == LET && before_init != p->functions)
    op(p, OP_CLONE_SCOPE);
  int before_loop = p->functions;
  int start = p->code->count, done = -1;
  if (!is(p, ";")) {
    expr(p, 1);
    done = op(p, OP_JF);
  }
  expect(p, ";");
  int body_jump = op(p, OP_JUMP), step = p->code->count;
  if (kind == LET)
    op(p, OP_CLONE_SCOPE);
  if (!is(p, ")")) {
    expr(p, 1);
    op(p, OP_POP);
  }
  expect(p, ")");
  emit(p, OP_JUMP, start, NULL);
  patch(p, body_jump);
  loop_body(p, step, false);
  if (kind == LET && before_loop == p->functions)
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
  check_single(p);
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
      p->conditional++;
      expr(p, 1);
      p->conditional--;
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
  int caught = p->scope;
  if (eat(p, "(")) {
    bool simple = p->t.kind == ID;
    element(p, simple ? CAUGHT : LET, NULL, 0, true, NULL);
    expect(p, ")");
    if (!simple) {
      // A pattern must not see what the block declares, which still may not
      // repeat its names. So they move to the scope of the block from here on.
      p->code->ins[caught - 1].names =
          scope_names(p, p->symbols, PARAMETERS | VARIABLES);
      scope(p);
      for (Symbol *s = p->symbols;
           s && s->owner == p->code && s->scope == caught; s = s->prev) {
        s->scope = p->scope;
        s->unset = false;
      }
    }
  } else
    op(p, OP_POP);
  body(p);
  if (p->scope != caught)
    leave(p);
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
  Obj *value = share(p, ".value", 6), *way = share(p, ".way", 4);
  bool discard = p->discard;
  scope(p);
  define_name(p, LET, way);
  define_name(p, LET, value);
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
static void function_statement(Parser *p, const char *start, bool hoisted) {
  Obj *name = id(p);
  Signature sig = function(p, start, name, FUNCTION, NULL);
  int kind = p->scope ? BLOCK_FUNCTION : VAR;
  bind_type(p, name, TY_ANY, kind)->signature = sig;
  if (hoisted) {
    last(p)->i = p->scope + 1;
    p->hoist += 3;
    p->inner += p->scope ? 3 : 0;
  }
  define_name(p, kind, name);
}
static void class_statement(Parser *p, const char *start) {
  if (is(p, "extends"))
    error(p, "expected a class name");
  Obj *name = id(p);
  bind_type(p, name, TY_ANY, LET)->unset = true;
  class(p, start, name);
  define_name(p, LET, name);
}
// A function that is all of a branch exists in its block once that has run.
static void branch(Parser *p) {
  const char *start = p->t.start;
  check_single(p);
  if (p->scope && eat(p, "function"))
    function_statement(p, start, false);
  else
    statement(p);
}
static void statement(Parser *p) {
  enter(p);
  const char *start = p->t.start;
  int kind = declaration(p);
  if (kind >= 0) {
    bindings(p, kind);
    semi(p);
  } else if (eat(p, ";")) {
  } else if (is(p, "{"))
    block(p);
  else if (eat(p, "function"))
    function_statement(p, start, true);
  else if (eat(p, "class"))
    class_statement(p, start);
  else if (eat(p, "if")) {
    paren(p);
    int no = op(p, OP_JF);
    branch(p);
    if (eat(p, "else")) {
      int end = op(p, OP_JUMP);
      patch(p, no);
      branch(p);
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
    if (p->code->script || p->code->role == BLOCK)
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
  p->t.next = p->plain = copy(p, src, len);
  advance(p);
  while (p->t.kind != END)
    statement(p);
  p->code->names = scope_names(p, p->symbols, PARAMETERS | VARIABLES);
  p->code->vars = scope_names(p, p->vars, VARIABLES);
  hoist_declarations(p, 0);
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
    if (s->name)
      s->name->symbol = NULL;
    p.allocated = s->allocated;
    mem(c, s, 0);
  }
  if (!ok) {
    free_code(c, f);
    return NULL;
  }
  return f;
}
