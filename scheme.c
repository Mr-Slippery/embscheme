#include "scheme.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <setjmp.h>
#include <float.h>
#include <math.h>
#include <stdint.h>

static char* my_strdup(const char* s) {
  size_t len = strlen(s) + 1;
  char* p = (char*)malloc(len);
  if (p) memcpy(p, s, len);
  return p;
}

enum {
  T_NIL, T_BOOL, T_NUM, T_SYM, T_STR, T_PAIR, T_PRIM, T_LAMBDA, T_PORT
};

struct scheme_val {
  int type;
  int gc_mark;
  struct scheme_val* gc_next;
  union {
    double num;
    int boolean;
    char* sym;
    char* str;
    struct { struct scheme_val* car; struct scheme_val* cdr; } pair;
    struct { scheme_cfn fn; char* name; } prim;
    struct { struct scheme_val* params; struct scheme_val* body; struct scheme_val* env; } lambda;
    FILE* port;
  };
};

struct scheme {
  scheme_val* cells;
  scheme_val* env;
  scheme_val* result;
  char err[256];
  int gc_thresh;
  int gc_count;
};

static void set_err(scheme* s, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s->err, sizeof(s->err), fmt, ap);
  va_end(ap);
}

static scheme_val* alloc_cell(scheme* s) {
  scheme_val* v = (scheme_val*)calloc(1, sizeof(scheme_val));
  if (!v) { set_err(s, "out of memory"); return NULL; }
  v->gc_next = s->cells;
  s->cells = v;
  s->gc_count++;
  return v;
}

static void mark(scheme_val* v) {
  if (!v || v->gc_mark) return;
  v->gc_mark = 1;
  switch (v->type) {
    case T_PAIR:
      mark(v->pair.car);
      mark(v->pair.cdr);
      break;
    case T_LAMBDA:
      mark(v->lambda.params);
      mark(v->lambda.body);
      mark(v->lambda.env);
      break;
  }
}

static void gc(scheme* s) {
  scheme_val** pp = &s->cells;
  scheme_val* v = s->cells;
  // mark roots
  mark(s->env);
  mark(s->result);
  // sweep
  while (v) {
    if (!v->gc_mark) {
      *pp = v->gc_next;
      if (v->type == T_STR) free(v->str);
      if (v->type == T_SYM) free(v->sym);
      if (v->type == T_PRIM) free(v->prim.name);
      free(v);
      v = *pp;
    } else {
      v->gc_mark = 0;
      pp = &v->gc_next;
      v = v->gc_next;
    }
  }
  s->gc_count = 0;
}

static scheme_val* intern(scheme* s, const char* name) {
  scheme_val* v = s->cells;
  while (v) {
    if (v->type == T_SYM && strcmp(v->sym, name) == 0) return v;
    v = v->gc_next;
  }
  v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_SYM;
      v->sym = my_strdup(name);
  return v;
}

// ---- Constructors ----

static scheme_val* make_nil(scheme* s) {
  scheme_val* v = alloc_cell(s);
  if (v) v->type = T_NIL;
  return v;
}

scheme_val* scheme_make_num(scheme* s, double n) {
  scheme_val* v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_NUM;
  v->num = n;
  return v;
}

scheme_val* scheme_make_bool(scheme* s, int b) {
  scheme_val* v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_BOOL;
  v->boolean = b;
  return v;
}

scheme_val* scheme_make_str(scheme* s, const char* str) {
  scheme_val* v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_STR;
  v->str = my_strdup(str);
  return v;
}

scheme_val* scheme_make_sym(scheme* s, const char* name) {
  return intern(s, name);
}

scheme_val* scheme_cons(scheme* s, scheme_val* a, scheme_val* d) {
  scheme_val* v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_PAIR;
  v->pair.car = a;
  v->pair.cdr = d;
  return v;
}

static scheme_val* make_prim(scheme* s, scheme_cfn fn, const char* name) {
  scheme_val* v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_PRIM;
  v->prim.fn = fn;
  v->prim.name = my_strdup(name);
  return v;
}

static scheme_val* make_lambda(scheme* s, scheme_val* params, scheme_val* body, scheme_val* env) {
  scheme_val* v = alloc_cell(s);
  if (!v) return NULL;
  v->type = T_LAMBDA;
  v->lambda.params = params;
  v->lambda.body = body;
  v->lambda.env = env;
  return v;
}

// ---- Predicates ----

int scheme_is_null(scheme_val* v) { return v && v->type == T_NIL; }
int scheme_is_bool(scheme_val* v) { return v && v->type == T_BOOL; }
int scheme_is_number(scheme_val* v) { return v && v->type == T_NUM; }
int scheme_is_symbol(scheme_val* v) { return v && v->type == T_SYM; }
int scheme_is_string(scheme_val* v) { return v && v->type == T_STR; }
int scheme_is_pair(scheme_val* v) { return v && v->type == T_PAIR; }
int scheme_is_procedure(scheme_val* v) { return v && (v->type == T_PRIM || v->type == T_LAMBDA); }

static int is_true(scheme_val* v) {
  return !(v->type == T_BOOL && !v->boolean);
}

// ---- Accessors ----

int scheme_bool_val(scheme_val* v) { return v->boolean; }
double scheme_num_val(scheme_val* v) { return v->num; }
const char* scheme_sym_name(scheme_val* v) { return v->sym; }
const char* scheme_str_val(scheme_val* v) { return v->str; }
scheme_val* scheme_car(scheme_val* v) { return v->pair.car; }
scheme_val* scheme_cdr(scheme_val* v) { return v->pair.cdr; }

// ---- Environment ----

// env = list of frames; each frame = alist: ((sym . val) ...)

static scheme_val* env_lookup(scheme* s, scheme_val* env, scheme_val* sym) {
  while (env && env->type == T_PAIR) {
    scheme_val* frame = env->pair.car;
    while (frame && frame->type == T_PAIR) {
      scheme_val* binding = frame->pair.car;
      if (binding->type == T_PAIR && binding->pair.car == sym) {
        return binding->pair.cdr;
      }
      frame = frame->pair.cdr;
    }
    env = env->pair.cdr;
  }
  set_err(s, "undefined variable: %s", sym->sym);
  return NULL;
}

static void env_set(scheme* s, scheme_val* env, scheme_val* sym, scheme_val* val) {
  while (env && env->type == T_PAIR) {
    scheme_val* frame = env->pair.car;
    while (frame && frame->type == T_PAIR) {
      scheme_val* binding = frame->pair.car;
      if (binding->type == T_PAIR && binding->pair.car == sym) {
        binding->pair.cdr = val;
        return;
      }
      frame = frame->pair.cdr;
    }
    env = env->pair.cdr;
  }
  set_err(s, "undefined variable (set!): %s", sym->sym);
}

static void env_define(scheme* s, scheme_val** env, scheme_val* sym, scheme_val* val) {
  if (!*env || (*env)->type == T_NIL) {
    *env = scheme_cons(s, make_nil(s), make_nil(s));
    if (s->err[0]) return;
  }
  scheme_val* frame = (*env)->pair.car;
  // check if already defined in first frame
  scheme_val* p = frame;
  while (p && p->type == T_PAIR) {
    scheme_val* binding = p->pair.car;
    if (binding->type == T_PAIR && binding->pair.car == sym) {
      binding->pair.cdr = val;
      return;
    }
    p = p->pair.cdr;
  }
  // prepend new binding
  (*env)->pair.car = scheme_cons(s, scheme_cons(s, sym, val), frame);
}

// ---- Parser ----

static scheme_val* read_expr(scheme* s, const char** p);

static void skip_ws(const char** p) {
  while (**p) {
    if (**p == ';') { while (**p && **p != '\n') (*p)++; }
    else if (isspace((unsigned char)**p)) (*p)++;
    else break;
  }
}

static int peek(const char** p) { skip_ws(p); return **p; }

static scheme_val* read_num(scheme* s, const char** p) {
  char buf[64], *bp = buf;
  if (**p == '-') { *bp++ = '-'; (*p)++; }
  while (**p && (isdigit((unsigned char)**p) || **p == '.')) *bp++ = *(*p)++;
  *bp = '\0';
  char* end;
  double n = strtod(buf, &end);
  if (end == buf) { set_err(s, "invalid number"); return NULL; }
  return scheme_make_num(s, n);
}

static scheme_val* read_str(scheme* s, const char** p) {
  char buf[1024], *bp = buf;
  const char* end = buf + sizeof(buf) - 1;
  (*p)++; // skip opening quote
  while (**p && **p != '"') {
    if (**p == '\\') {
      (*p)++;
      switch (**p) {
        case 'n': *bp++ = '\n'; break;
        case 't': *bp++ = '\t'; break;
        case '\\': *bp++ = '\\'; break;
        case '"': *bp++ = '"'; break;
        default: *bp++ = **p; break;
      }
    } else {
      *bp++ = **p;
    }
    if (bp >= end) break;
    (*p)++;
  }
  if (**p == '"') (*p)++;
  *bp = '\0';
  return scheme_make_str(s, buf);
}

static scheme_val* read_sym_or_num(scheme* s, const char** p) {
  const char* start = *p;
  if (**p == '+' || **p == '-') {
    (*p)++;
    if (**p && (isdigit((unsigned char)**p) || **p == '.'))
      return read_num(s, &start);
    // otherwise it's a symbol starting with +/-
    while (**p && !isspace((unsigned char)**p) && **p != '(' && **p != ')' && **p != '\'' && **p != '"' && **p != ';')
      (*p)++;
  } else if (**p && (isdigit((unsigned char)**p) || (**p == '-' && (*p)[1] && isdigit((unsigned char)(*p)[1])))) {
    return read_num(s, p);
  } else {
    while (**p && !isspace((unsigned char)**p) && **p != '(' && **p != ')' && **p != '\'' && **p != '"' && **p != ';')
      (*p)++;
  }
  if (*p == start) { set_err(s, "unexpected EOF"); return NULL; }
  // create symbol from token
  char saved = **p;
  **((char**)p) = '\0';
  scheme_val* sym = intern(s, start);
  **((char**)p) = saved;
  return sym;
}

static scheme_val* read_list(scheme* s, const char** p) {
  (*p)++; // skip '('
  if (peek(p) == ')') { (*p)++; return make_nil(s); }
  scheme_val* head = NULL;
  scheme_val** tail = &head;
  while (1) {
    if (peek(p) == ')') { (*p)++; break; }
    if (peek(p) == '.') {
      // dotted pair
      (*p)++;
      scheme_val* cdr = read_expr(s, p);
      if (s->err[0]) return NULL;
      if (peek(p) != ')') { set_err(s, "expected ) after dot"); return NULL; }
      (*p)++;
      *tail = cdr;
      return head;
    }
    scheme_val* expr = read_expr(s, p);
    if (s->err[0]) return NULL;
    *tail = scheme_cons(s, expr, make_nil(s));
    if (s->err[0]) return NULL;
    tail = &((*tail)->pair.cdr);
  }
  return head;
}

static scheme_val* read_expr(scheme* s, const char** p) {
  skip_ws(p);
  if (!**p) return NULL;
  int c = **p;
  if (c == '(') return read_list(s, p);
  if (c == ')') { set_err(s, "unexpected )"); return NULL; }
  if (c == '\'') {
    (*p)++;
    scheme_val* expr = read_expr(s, p);
    if (!expr || s->err[0]) return NULL;
    return scheme_cons(s, intern(s, "quote"), scheme_cons(s, expr, make_nil(s)));
  }
  if (c == '`') {
    (*p)++;
    scheme_val* expr = read_expr(s, p);
    if (!expr || s->err[0]) return NULL;
    return scheme_cons(s, intern(s, "quasiquote"), scheme_cons(s, expr, make_nil(s)));
  }
  if (c == ',') {
    (*p)++;
    if (**p == '@') {
      (*p)++;
      scheme_val* expr = read_expr(s, p);
      if (!expr || s->err[0]) return NULL;
      return scheme_cons(s, intern(s, "unquote-splicing"), scheme_cons(s, expr, make_nil(s)));
    }
    scheme_val* expr = read_expr(s, p);
    if (!expr || s->err[0]) return NULL;
    return scheme_cons(s, intern(s, "unquote"), scheme_cons(s, expr, make_nil(s)));
  }
  if (c == '"') return read_str(s, p);
  if (c == '#') {
    (*p)++;
    if (**p == 't' || **p == 'T') { (*p)++; return scheme_make_bool(s, 1); }
    if (**p == 'f' || **p == 'F') { (*p)++; return scheme_make_bool(s, 0); }
    // #\x for characters
    if (**p == '\\') {
      (*p)++;
      // simplified: just return the char as a number
      double ch = (unsigned char)**p;
      if (**p) (*p)++;
      return scheme_make_num(s, ch);
    }
    set_err(s, "invalid # syntax");
    return NULL;
  }
  return read_sym_or_num(s, p);
}

static scheme_val* read_exprs(scheme* s, const char** p) {
  scheme_val* head = NULL;
  scheme_val** tail = &head;
  while (**p) {
    skip_ws(p);
    if (!**p) break;
    scheme_val* expr = read_expr(s, p);
    if (s->err[0]) return NULL;
    if (!expr) break;
    *tail = scheme_cons(s, expr, make_nil(s));
    if (s->err[0]) return NULL;
    tail = &((*tail)->pair.cdr);
  }
  return head;
}

// ---- Evaluator ----

static scheme_val* eval(scheme* s, scheme_val* expr, scheme_val* env);
static scheme_val* apply(scheme* s, scheme_val* fn, scheme_val* args);
static scheme_val* eval_list(scheme* s, scheme_val* exprs, scheme_val* env);

static scheme_val* eval_if(scheme* s, scheme_val* expr, scheme_val* env) {
  // (if test then else)
  scheme_val* test = eval(s, expr->pair.car, env);
  if (s->err[0]) return NULL;
  scheme_val* rest = expr->pair.cdr;
  if (is_true(test)) {
    return eval(s, rest->pair.car, env);
  } else if (rest->pair.cdr->type != T_NIL) {
    return eval(s, rest->pair.cdr->pair.car, env);
  }
  return make_nil(s);
}

static scheme_val* eval_lambda(scheme* s, scheme_val* expr, scheme_val* env) {
  // (lambda params body...)
  return make_lambda(s, expr->pair.car, expr->pair.cdr, env);
}

static scheme_val* eval_define(scheme* s, scheme_val* expr, scheme_val** env) {
  // (define var val) or (define (var params...) body...)
  scheme_val* car = expr->pair.car;
  scheme_val* val;
  if (car->type == T_PAIR) {
    // (define (fn params...) body...)
    scheme_val* fn_sym = car->pair.car;
    scheme_val* fn_params = car->pair.cdr;
    val = make_lambda(s, fn_params, expr->pair.cdr, *env);
    if (s->err[0]) return NULL;
    env_define(s, env, fn_sym, val);
    return fn_sym;
  }
  val = eval(s, expr->pair.cdr->pair.car, *env);
  if (s->err[0]) return NULL;
  env_define(s, env, car, val);
  if (s->err[0]) return NULL;
  return car;
}

static scheme_val* eval_set(scheme* s, scheme_val* expr, scheme_val* env) {
  scheme_val* sym = expr->pair.car;
  scheme_val* val = eval(s, expr->pair.cdr->pair.car, env);
  if (s->err[0]) return NULL;
  env_set(s, env, sym, val);
  if (s->err[0]) return NULL;
  return val;
}

static scheme_val* eval_begin(scheme* s, scheme_val* exprs, scheme_val* env) {
  scheme_val* result = make_nil(s);
  while (exprs && exprs->type == T_PAIR) {
    result = eval(s, exprs->pair.car, env);
    if (s->err[0]) return NULL;
    exprs = exprs->pair.cdr;
  }
  return result;
}

static scheme_val* eval_and(scheme* s, scheme_val* exprs, scheme_val* env) {
  while (exprs && exprs->type == T_PAIR) {
    scheme_val* v = eval(s, exprs->pair.car, env);
    if (s->err[0]) return NULL;
    if (!is_true(v) || exprs->pair.cdr->type == T_NIL) return v;
    exprs = exprs->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* eval_or(scheme* s, scheme_val* exprs, scheme_val* env) {
  while (exprs && exprs->type == T_PAIR) {
    scheme_val* v = eval(s, exprs->pair.car, env);
    if (s->err[0]) return NULL;
    if (is_true(v)) return v;
    exprs = exprs->pair.cdr;
  }
  return scheme_make_bool(s, 0);
}

static scheme_val* eval_cond(scheme* s, scheme_val* clauses, scheme_val* env) {
  while (clauses && clauses->type == T_PAIR) {
    scheme_val* clause = clauses->pair.car;
    if (clause->type != T_PAIR) { set_err(s, "bad clause in cond"); return NULL; }
    scheme_val* test = clause->pair.car;
    scheme_val* rest = clause->pair.cdr;
    if (test->type == T_SYM && strcmp(test->sym, "else") == 0) {
      return eval_begin(s, rest, env);
    }
    scheme_val* t = eval(s, test, env);
    if (s->err[0]) return NULL;
    if (is_true(t)) {
      if (rest->type == T_NIL) return t;
      // check for => (arrow)
      if (rest->pair.car->type == T_SYM && strcmp(rest->pair.car->sym, "=>") == 0) {
        scheme_val* fn = eval(s, rest->pair.cdr->pair.car, env);
        if (s->err[0]) return NULL;
        return apply(s, fn, scheme_cons(s, t, make_nil(s)));
      }
      return eval_begin(s, rest, env);
    }
    clauses = clauses->pair.cdr;
  }
  return make_nil(s);
}

static scheme_val* eval_let(scheme* s, scheme_val* expr, scheme_val* env) {
  // (let ((var val) ...) body...)
  scheme_val* bindings = expr->pair.car;
  scheme_val* body = expr->pair.cdr;
  scheme_val* params = make_nil(s);
  scheme_val* args = make_nil(s);
  scheme_val** pp = &params;
  scheme_val** aa = &args;
  while (bindings && bindings->type == T_PAIR) {
    scheme_val* binding = bindings->pair.car;
    if (binding->type != T_PAIR || binding->pair.cdr->type != T_PAIR) {
      set_err(s, "bad let binding");
      return NULL;
    }
    *pp = scheme_cons(s, binding->pair.car, make_nil(s));
    scheme_val* val = eval(s, binding->pair.cdr->pair.car, env);
    if (s->err[0]) return NULL;
    *aa = scheme_cons(s, val, make_nil(s));
    if (s->err[0]) return NULL;
    pp = &((*pp)->pair.cdr);
    aa = &((*aa)->pair.cdr);
    bindings = bindings->pair.cdr;
  }
  scheme_val* fn = make_lambda(s, params, body, env);
  return apply(s, fn, args);
}

static scheme_val* eval_let_star(scheme* s, scheme_val* expr, scheme_val* env) {
  // desugar (let* ((v1 e1) (v2 e2)) body) -> (let ((v1 e1)) (let ((v2 e2)) body))
  scheme_val* bindings = expr->pair.car;
  scheme_val* body = expr->pair.cdr;
  // bind sequentially
  scheme_val* new_env = env;
  while (bindings && bindings->type == T_PAIR) {
    scheme_val* binding = bindings->pair.car;
    scheme_val* var = binding->pair.car;
    scheme_val* val_expr = binding->pair.cdr->pair.car;
    scheme_val* val = eval(s, val_expr, new_env);
    if (s->err[0]) return NULL;
    new_env = scheme_cons(s, scheme_cons(s, scheme_cons(s, var, val), make_nil(s)), new_env);
    if (s->err[0]) return NULL;
    bindings = bindings->pair.cdr;
  }
  return eval_begin(s, body, new_env);
}

static scheme_val* eval_letrec(scheme* s, scheme_val* expr, scheme_val* env) {
  // (letrec ((var val) ...) body...)
  scheme_val* bindings = expr->pair.car;
  scheme_val* body = expr->pair.cdr;
  // create frame with all vars bound to undefined (will overwrite)
  scheme_val* frame = make_nil(s);
  scheme_val** fpp = &frame;
  scheme_val* vars = bindings;
  while (vars && vars->type == T_PAIR) {
    *fpp = scheme_cons(s, scheme_cons(s, vars->pair.car->pair.car, make_nil(s)), make_nil(s));
    if (s->err[0]) return NULL;
    fpp = &((*fpp)->pair.cdr);
    vars = vars->pair.cdr;
  }
  scheme_val* new_env = scheme_cons(s, frame, env);
  if (s->err[0]) return NULL;
  // evaluate values in new env
  vars = bindings;
  scheme_val* fp = frame;
  while (vars && vars->type == T_PAIR) {
    scheme_val* val = eval(s, vars->pair.car->pair.cdr->pair.car, new_env);
    if (s->err[0]) return NULL;
    // set in frame
    ((scheme_val*)fp->pair.car)->pair.cdr = val;
    vars = vars->pair.cdr;
    fp = fp->pair.cdr;
  }
  return eval_begin(s, body, new_env);
}

static scheme_val* eval_quasiquote(scheme* s, scheme_val* expr, scheme_val* env, int depth);
static scheme_val* expand_qq(scheme* s, scheme_val* v, scheme_val* env, int depth) {
  if (v->type == T_PAIR) {
    if (v->pair.car->type == T_SYM && strcmp(v->pair.car->sym, "unquote") == 0 && depth == 0) {
      if (v->pair.cdr->type == T_PAIR)
        return eval(s, v->pair.cdr->pair.car, env);
      return v;
    }
    if (v->pair.car->type == T_SYM && strcmp(v->pair.car->sym, "quasiquote") == 0) {
      return eval_quasiquote(s, v, env, depth + 1);
    }
    if (v->pair.car->type == T_PAIR && v->pair.car->pair.car->type == T_SYM
        && strcmp(v->pair.car->pair.car->sym, "unquote-splicing") == 0 && depth == 0) {
      scheme_val* lst = eval(s, v->pair.car->pair.cdr->pair.car, env);
      if (s->err[0]) return NULL;
      scheme_val* rest = expand_qq(s, v->pair.cdr, env, depth);
      if (s->err[0]) return NULL;
      // splice: prepend lst elements to rest
      if (lst->type == T_NIL) return rest;
      // find end of lst and append rest
      scheme_val* tail = lst;
      while (tail->pair.cdr->type == T_PAIR) tail = tail->pair.cdr;
      tail->pair.cdr = rest;
      return lst;
    }
    scheme_val* a = expand_qq(s, v->pair.car, env, depth);
    if (s->err[0]) return NULL;
    scheme_val* d = expand_qq(s, v->pair.cdr, env, depth);
    if (s->err[0]) return NULL;
    return scheme_cons(s, a, d);
  }
  return v;
}

static scheme_val* eval_quasiquote(scheme* s, scheme_val* expr, scheme_val* env, int depth) {
  if (expr->pair.cdr->type == T_PAIR)
    return expand_qq(s, expr->pair.cdr->pair.car, env, depth);
  return make_nil(s);
}

static scheme_val* eval(scheme* s, scheme_val* expr, scheme_val* env) {
  if (!expr) return NULL;
  switch (expr->type) {
    case T_NUM: case T_STR: case T_BOOL: case T_NIL:
      return expr;
    case T_SYM:
      return env_lookup(s, env, expr);
    case T_PAIR: {
      scheme_val* head = expr->pair.car;
      scheme_val* args = expr->pair.cdr;
      if (head->type == T_SYM) {
        const char* op = head->sym;
        if (strcmp(op, "quote") == 0) {
          if (args->type == T_PAIR) return args->pair.car;
          return make_nil(s);
        }
        if (strcmp(op, "if") == 0) return eval_if(s, args, env);
        if (strcmp(op, "lambda") == 0) return eval_lambda(s, args, env);
        if (strcmp(op, "define") == 0) return eval_define(s, args, &env);
        if (strcmp(op, "set!") == 0) return eval_set(s, args, env);
        if (strcmp(op, "begin") == 0) return eval_begin(s, args, env);
        if (strcmp(op, "and") == 0) return eval_and(s, args, env);
        if (strcmp(op, "or") == 0) return eval_or(s, args, env);
        if (strcmp(op, "cond") == 0) return eval_cond(s, args, env);
        if (strcmp(op, "let") == 0) return eval_let(s, args, env);
        if (strcmp(op, "let*") == 0) return eval_let_star(s, args, env);
        if (strcmp(op, "letrec") == 0) return eval_letrec(s, args, env);
        if (strcmp(op, "quasiquote") == 0) return eval_quasiquote(s, expr, env, 0);
        if (strcmp(op, "unquote") == 0) { set_err(s, "unquote outside quasiquote"); return NULL; }
      }
      // application
      scheme_val* fn = eval(s, head, env);
      if (s->err[0] || !fn) return NULL;
      scheme_val* arg_vals = eval_list(s, args, env);
      if (s->err[0]) return NULL;
      return apply(s, fn, arg_vals);
    }
    default:
      set_err(s, "cannot evaluate");
      return NULL;
  }
}

static scheme_val* eval_list(scheme* s, scheme_val* exprs, scheme_val* env) {
  if (!exprs || exprs->type == T_NIL) return make_nil(s);
  scheme_val* head = NULL;
  scheme_val** tail = &head;
  while (exprs && exprs->type == T_PAIR) {
    scheme_val* v = eval(s, exprs->pair.car, env);
    if (s->err[0]) return NULL;
    *tail = scheme_cons(s, v, make_nil(s));
    if (s->err[0]) return NULL;
    tail = &((*tail)->pair.cdr);
    exprs = exprs->pair.cdr;
  }
  // handle dotted list in arguments
  if (exprs && exprs->type != T_NIL) {
    *tail = exprs;
  }
  return head;
}

static scheme_val* apply(scheme* s, scheme_val* fn, scheme_val* args) {
  if (!fn) return NULL;
  if (fn->type == T_PRIM) {
    return fn->prim.fn(s, args);
  }
  if (fn->type == T_LAMBDA) {
    // create new frame
    scheme_val* params = fn->lambda.params;
    scheme_val* arg_ptr = args;
    scheme_val* frame = make_nil(s);
    int variadic = 0;
    // check for variadic lambda: (lambda x ...) or (lambda (x . y) ...)
    if (params->type == T_SYM) {
      // (lambda x body...) -> bind all args to x
      frame = scheme_cons(s, scheme_cons(s, params, arg_ptr), make_nil(s));
      variadic = 1;
    } else {
      scheme_val** fp = &frame;
      while (params && params->type == T_PAIR) {
        if (params->pair.cdr->type != T_PAIR && params->pair.cdr->type != T_NIL) {
          // dotted param list: (lambda (x . y) body...)
          scheme_val* rest = arg_ptr;
          *fp = scheme_cons(s, scheme_cons(s, params->pair.car, rest), make_nil(s));
          fp = &((*fp)->pair.cdr);
          params = params->pair.cdr;
          break;
        }
        if (!arg_ptr || (arg_ptr->type != T_PAIR && arg_ptr->type != T_NIL)) {
          set_err(s, "too few arguments");
          return NULL;
        }
        *fp = scheme_cons(s, scheme_cons(s, params->pair.car, arg_ptr->pair.car), make_nil(s));
        if (s->err[0]) return NULL;
        fp = &((*fp)->pair.cdr);
        params = params->pair.cdr;
        arg_ptr = arg_ptr->pair.cdr;
      }
      if (params->type == T_SYM) {
        // rest args
        *fp = scheme_cons(s, scheme_cons(s, params, arg_ptr), make_nil(s));
        variadic = 1;
      } else {
        // remaining unchecked args
        if (!variadic && arg_ptr && arg_ptr->type != T_NIL) {
          set_err(s, "too many arguments");
          return NULL;
        }
        if (!variadic && params && params->type != T_NIL) {
          set_err(s, "too few arguments");
          return NULL;
        }
      }
    }
    scheme_val* new_env = scheme_cons(s, frame, fn->lambda.env);
    if (s->err[0]) return NULL;
    return eval_begin(s, fn->lambda.body, new_env);
  }
  set_err(s, "not a procedure");
  return NULL;
}

// ---- Printing ----

static void write_val(scheme* s, scheme_val* v, int display) {
  if (!v) { printf("#<null>"); return; }
  switch (v->type) {
    case T_NIL: printf("()"); break;
    case T_BOOL: printf(v->boolean ? "#t" : "#f"); break;
    case T_NUM: {
      if (v->num == (double)(long long)v->num)
        printf("%lld", (long long)v->num);
      else
        printf("%g", v->num);
      break;
    }
    case T_SYM: printf("%s", v->sym); break;
    case T_STR:
      if (display) {
        printf("%s", v->str);
      } else {
        putchar('"');
        for (char* p = v->str; *p; p++) {
          if (*p == '"' || *p == '\\') putchar('\\');
          putchar(*p);
        }
        putchar('"');
      }
      break;
    case T_PAIR: {
      putchar('(');
      write_val(s, v->pair.car, display);
      v = v->pair.cdr;
      while (v && v->type == T_PAIR) {
        printf(" ");
        write_val(s, v->pair.car, display);
        v = v->pair.cdr;
      }
      if (v && v->type != T_NIL) {
        printf(" . ");
        write_val(s, v, display);
      }
      putchar(')');
      break;
    }
    case T_PRIM: printf("#<procedure %s>", v->prim.name); break;
    case T_LAMBDA: printf("#<lambda>"); break;
    case T_PORT: printf("#<port>"); break;
    default: printf("#<unknown>"); break;
  }
}

void scheme_write(scheme* s, scheme_val* v) { write_val(s, v, 0); }

// Print to string buffer
const char* scheme_str(scheme* s, scheme_val* v) {
  static char buf[1024];
  (void)s;
  if (!v) return "#<null>";
  switch (v->type) {
    case T_NIL: return "()";
    case T_BOOL: return v->boolean ? "#t" : "#f";
    case T_NUM: {
      if (v->num == (double)(long long)v->num)
        snprintf(buf, sizeof(buf), "%lld", (long long)v->num);
      else
        snprintf(buf, sizeof(buf), "%g", v->num);
      return buf;
    }
    case T_SYM: return v->sym;
    case T_STR: return v->str;
    case T_PAIR: {
      // use a scratch buffer approach
      snprintf(buf, sizeof(buf), "#<pair>");
      return buf;
    }
    case T_PRIM: {
      snprintf(buf, sizeof(buf), "#<procedure %s>", v->prim.name);
      return buf;
    }
    case T_LAMBDA: return "#<lambda>";
    default: return "#<unknown>";
  }
}

// ---- Primitives ----

static scheme_val* prim_plus(scheme* s, scheme_val* args) {
  double sum = 0;
  while (args && args->type == T_PAIR) {
    if (args->pair.car->type != T_NUM) { set_err(s, "+: expected number"); return NULL; }
    sum += args->pair.car->num;
    args = args->pair.cdr;
  }
  return scheme_make_num(s, sum);
}

static scheme_val* prim_minus(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "-: expected at least one argument"); return NULL; }
  if (args->pair.car->type != T_NUM) { set_err(s, "-: expected number"); return NULL; }
  double result = args->pair.car->num;
  args = args->pair.cdr;
  if (!args || args->type == T_NIL) return scheme_make_num(s, -result);
  while (args && args->type == T_PAIR) {
    if (args->pair.car->type != T_NUM) { set_err(s, "-: expected number"); return NULL; }
    result -= args->pair.car->num;
    args = args->pair.cdr;
  }
  return scheme_make_num(s, result);
}

static scheme_val* prim_mul(scheme* s, scheme_val* args) {
  double prod = 1;
  while (args && args->type == T_PAIR) {
    if (args->pair.car->type != T_NUM) { set_err(s, "*: expected number"); return NULL; }
    prod *= args->pair.car->num;
    args = args->pair.cdr;
  }
  return scheme_make_num(s, prod);
}

static scheme_val* prim_div(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "/: expected at least one argument"); return NULL; }
  if (args->pair.car->type != T_NUM) { set_err(s, "/: expected number"); return NULL; }
  double result = args->pair.car->num;
  args = args->pair.cdr;
  if (!args || args->type == T_NIL) return scheme_make_num(s, 1.0 / result);
  while (args && args->type == T_PAIR) {
    if (args->pair.car->type != T_NUM) { set_err(s, "/: expected number"); return NULL; }
    if (args->pair.car->num == 0) { set_err(s, "/: division by zero"); return NULL; }
    result /= args->pair.car->num;
    args = args->pair.cdr;
  }
  return scheme_make_num(s, result);
}

static scheme_val* prim_eq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  scheme_val* a = args->pair.car;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    scheme_val* b = args->pair.car;
    int eq = 0;
    if (a->type != b->type) return scheme_make_bool(s, 0);
    switch (a->type) {
      case T_NIL: eq = 1; break;
      case T_BOOL: eq = a->boolean == b->boolean; break;
      case T_NUM: eq = a->num == b->num; break;
      case T_SYM: eq = strcmp(a->sym, b->sym) == 0; break;
      case T_STR: eq = strcmp(a->str, b->str) == 0; break;
      case T_PAIR: eq = (a->pair.car == b->pair.car && a->pair.cdr == b->pair.cdr); break;
      default: eq = (a == b); break;
    }
    if (!eq) return scheme_make_bool(s, 0);
    a = b;
    args = args->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* prim_lt(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  double prev = args->pair.car->num;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    double curr = args->pair.car->num;
    if (!(prev < curr)) return scheme_make_bool(s, 0);
    prev = curr;
    args = args->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* prim_gt(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  double prev = args->pair.car->num;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    double curr = args->pair.car->num;
    if (!(prev > curr)) return scheme_make_bool(s, 0);
    prev = curr;
    args = args->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* prim_lte(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  double prev = args->pair.car->num;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    double curr = args->pair.car->num;
    if (!(prev <= curr)) return scheme_make_bool(s, 0);
    prev = curr;
    args = args->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* prim_gte(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  double prev = args->pair.car->num;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    double curr = args->pair.car->num;
    if (!(prev >= curr)) return scheme_make_bool(s, 0);
    prev = curr;
    args = args->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* prim_cons(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "cons: expected 2 arguments");
    return NULL;
  }
  return scheme_cons(s, args->pair.car, args->pair.cdr->pair.car);
}

static scheme_val* prim_car(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.car->type != T_PAIR) {
    set_err(s, "car: expected pair");
    return NULL;
  }
  return args->pair.car->pair.car;
}

static scheme_val* prim_cdr(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.car->type != T_PAIR) {
    set_err(s, "cdr: expected pair");
    return NULL;
  }
  return args->pair.car->pair.cdr;
}

static scheme_val* prim_set_car(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "set-car!: expected 2 arguments");
    return NULL;
  }
  if (args->pair.car->type != T_PAIR) {
    set_err(s, "set-car!: expected pair");
    return NULL;
  }
  args->pair.car->pair.car = args->pair.cdr->pair.car;
  return args->pair.car;
}

static scheme_val* prim_set_cdr(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "set-cdr!: expected 2 arguments");
    return NULL;
  }
  if (args->pair.car->type != T_PAIR) {
    set_err(s, "set-cdr!: expected pair");
    return NULL;
  }
  args->pair.car->pair.cdr = args->pair.cdr->pair.car;
  return args->pair.car;
}

static scheme_val* prim_list(scheme* s, scheme_val* args) {
  (void)s;
  return args;
}

static scheme_val* prim_display(scheme* s, scheme_val* args) {
  if (args && args->type == T_PAIR) {
    write_val(s, args->pair.car, 1);
  }
  return make_nil(s);
}

static scheme_val* prim_newline(scheme* s, scheme_val* args) {
  (void)s; (void)args;
  putchar('\n');
  return make_nil(s);
}

static scheme_val* prim_not(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  return scheme_make_bool(s, !is_true(args->pair.car));
}

static scheme_val* prim_nullq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_null(args->pair.car));
}

static scheme_val* prim_pairq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_pair(args->pair.car));
}

static scheme_val* prim_numberq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_number(args->pair.car));
}

static scheme_val* prim_symbolq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_symbol(args->pair.car));
}

static scheme_val* prim_stringq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_string(args->pair.car));
}

static scheme_val* prim_boolq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_bool(args->pair.car));
}

static scheme_val* prim_procedureq(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 0);
  return scheme_make_bool(s, scheme_is_procedure(args->pair.car));
}

static scheme_val* prim_eqv(scheme* s, scheme_val* args) {
  // eqv? - same as eq? for our purposes
  return prim_eq(s, args);
}

static scheme_val* prim_equal(scheme* s, scheme_val* args) {
  // equal? - structural equality
  if (!args || args->type != T_PAIR) return scheme_make_bool(s, 1);
  scheme_val* a = args->pair.car;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    scheme_val* b = args->pair.car;
    int eq = 0;
    if (a->type != b->type) return scheme_make_bool(s, 0);
    switch (a->type) {
      case T_NIL: eq = 1; break;
      case T_BOOL: eq = a->boolean == b->boolean; break;
      case T_NUM: eq = a->num == b->num; break;
      case T_SYM: eq = strcmp(a->sym, b->sym) == 0; break;
      case T_STR: eq = strcmp(a->str, b->str) == 0; break;
      case T_PAIR: {
        // recursive comparison of pairs
        scheme_val* a1 = a;
        scheme_val* b1 = b;
        while (a1 && a1->type == T_PAIR && b1 && b1->type == T_PAIR) {
          if (!is_true(prim_equal(s, scheme_cons(s, a1->pair.car, scheme_cons(s, b1->pair.car, make_nil(s))))))
            return scheme_make_bool(s, 0);
          a1 = a1->pair.cdr;
          b1 = b1->pair.cdr;
        }
        eq = (a1 && b1 && a1->type == T_NIL && b1->type == T_NIL);
        break;
      }
      default: eq = (a == b); break;
    }
    if (!eq) return scheme_make_bool(s, 0);
    a = b;
    args = args->pair.cdr;
  }
  return scheme_make_bool(s, 1);
}

static scheme_val* prim_abs(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "abs: expected number"); return NULL; }
  double n = args->pair.car->num;
  return scheme_make_num(s, n < 0 ? -n : n);
}

static scheme_val* prim_max_min(scheme* s, scheme_val* args, int find_max) {
  if (!args || args->type != T_PAIR) { set_err(s, "expected at least one argument"); return NULL; }
  double result = args->pair.car->num;
  args = args->pair.cdr;
  while (args && args->type == T_PAIR) {
    double n = args->pair.car->num;
    if (find_max ? (n > result) : (n < result)) result = n;
    args = args->pair.cdr;
  }
  return scheme_make_num(s, result);
}

static scheme_val* prim_max(scheme* s, scheme_val* args) { return prim_max_min(s, args, 1); }
static scheme_val* prim_min(scheme* s, scheme_val* args) { return prim_max_min(s, args, 0); }

static scheme_val* prim_modulo(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "modulo: expected 2 arguments");
    return NULL;
  }
  double a = args->pair.car->num;
  double b = args->pair.cdr->pair.car->num;
  if (b == 0) { set_err(s, "modulo: division by zero"); return NULL; }
  return scheme_make_num(s, fmod(a, b));
}

static scheme_val* prim_remainder(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "remainder: expected 2 arguments");
    return NULL;
  }
  double a = args->pair.car->num;
  double b = args->pair.cdr->pair.car->num;
  if (b == 0) { set_err(s, "remainder: division by zero"); return NULL; }
  return scheme_make_num(s, fmod(a, b));
}

static scheme_val* prim_floor(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "floor: expected number"); return NULL; }
  return scheme_make_num(s, floor(args->pair.car->num));
}

static scheme_val* prim_ceiling(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "ceiling: expected number"); return NULL; }
  return scheme_make_num(s, ceil(args->pair.car->num));
}

static scheme_val* prim_expt(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "expt: expected 2 arguments");
    return NULL;
  }
  return scheme_make_num(s, pow(args->pair.car->num, args->pair.cdr->pair.car->num));
}

static scheme_val* prim_sqrt(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "sqrt: expected number"); return NULL; }
  return scheme_make_num(s, sqrt(args->pair.car->num));
}

static scheme_val* prim_length(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { return scheme_make_num(s, 0); }
  scheme_val* lst = args->pair.car;
  double n = 0;
  while (lst && lst->type == T_PAIR) { n++; lst = lst->pair.cdr; }
  return scheme_make_num(s, n);
}

static scheme_val* prim_append(scheme* s, scheme_val* args) {
  if (!args || args->type == T_NIL) return make_nil(s);
  // collect all lists
  scheme_val* result = make_nil(s);
  scheme_val** tail = &result;
  while (args && args->type == T_PAIR) {
    scheme_val* lst = args->pair.car;
    while (lst && lst->type == T_PAIR) {
      *tail = scheme_cons(s, lst->pair.car, make_nil(s));
      if (s->err[0]) return NULL;
      tail = &((*tail)->pair.cdr);
      lst = lst->pair.cdr;
    }
    args = args->pair.cdr;
  }
  return result;
}

static scheme_val* prim_reverse(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "reverse: expected list"); return NULL; }
  scheme_val* lst = args->pair.car;
  scheme_val* result = make_nil(s);
  while (lst && lst->type == T_PAIR) {
    result = scheme_cons(s, lst->pair.car, result);
    if (s->err[0]) return NULL;
    lst = lst->pair.cdr;
  }
  return result;
}

static scheme_val* prim_member_assoc(scheme* s, scheme_val* args, int mode) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "expected 2 arguments");
    return NULL;
  }
  scheme_val* key = args->pair.car;
  scheme_val* lst = args->pair.cdr->pair.car;
  while (lst && lst->type == T_PAIR) {
    if (mode == 0) {
      if (is_true(prim_equal(s, scheme_cons(s, key, scheme_cons(s, lst->pair.car, make_nil(s))))))
        return lst;
    } else {
      if (lst->pair.car->type == T_PAIR && is_true(prim_equal(s, scheme_cons(s, key, scheme_cons(s, lst->pair.car->pair.car, make_nil(s))))))
        return lst->pair.car;
    }
    lst = lst->pair.cdr;
  }
  return scheme_make_bool(s, 0);
}

static scheme_val* prim_member(scheme* s, scheme_val* args) {
  return prim_member_assoc(s, args, 0);
}

static scheme_val* prim_assoc(scheme* s, scheme_val* args) {
  return prim_member_assoc(s, args, 1);
}

static scheme_val* prim_map(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "map: expected procedure and list");
    return NULL;
  }
  scheme_val* fn = args->pair.car;
  scheme_val* lst = args->pair.cdr->pair.car;
  scheme_val* result = make_nil(s);
  scheme_val** tail = &result;
  while (lst && lst->type == T_PAIR) {
    scheme_val* app = apply(s, fn, scheme_cons(s, lst->pair.car, make_nil(s)));
    if (s->err[0]) return NULL;
    *tail = scheme_cons(s, app, make_nil(s));
    if (s->err[0]) return NULL;
    tail = &((*tail)->pair.cdr);
    lst = lst->pair.cdr;
  }
  return result;
}

static scheme_val* prim_filter(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "filter: expected procedure and list");
    return NULL;
  }
  scheme_val* fn = args->pair.car;
  scheme_val* lst = args->pair.cdr->pair.car;
  scheme_val* result = make_nil(s);
  scheme_val** tail = &result;
  while (lst && lst->type == T_PAIR) {
    scheme_val* test = apply(s, fn, scheme_cons(s, lst->pair.car, make_nil(s)));
    if (s->err[0]) return NULL;
    if (is_true(test)) {
      *tail = scheme_cons(s, lst->pair.car, make_nil(s));
      if (s->err[0]) return NULL;
      tail = &((*tail)->pair.cdr);
    }
    lst = lst->pair.cdr;
  }
  return result;
}

static scheme_val* prim_for_each(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "for-each: expected procedure and list");
    return NULL;
  }
  scheme_val* fn = args->pair.car;
  scheme_val* lst = args->pair.cdr->pair.car;
  while (lst && lst->type == T_PAIR) {
    apply(s, fn, scheme_cons(s, lst->pair.car, make_nil(s)));
    if (s->err[0]) return NULL;
    lst = lst->pair.cdr;
  }
  return make_nil(s);
}

static scheme_val* prim_number_to_string(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "number->string: expected number"); return NULL; }
  char buf[64];
  double n = args->pair.car->num;
  if (n == (double)(long long)n)
    snprintf(buf, sizeof(buf), "%lld", (long long)n);
  else
    snprintf(buf, sizeof(buf), "%g", n);
  return scheme_make_str(s, buf);
}

static scheme_val* prim_string_to_number(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "string->number: expected string"); return NULL; }
  const char* str = args->pair.car->str;
  char* end;
  double n = strtod(str, &end);
  if (end == str || *end) { set_err(s, "string->number: invalid number"); return NULL; }
  return scheme_make_num(s, n);
}

static scheme_val* prim_symbol_to_string(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "symbol->string: expected symbol"); return NULL; }
  return scheme_make_str(s, args->pair.car->sym);
}

static scheme_val* prim_string_to_symbol(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "string->symbol: expected string"); return NULL; }
  return intern(s, args->pair.car->str);
}

static scheme_val* prim_read(scheme* s, scheme_val* args) {
  (void)args;
  // read from stdin
  char buf[4096];
  int c, i = 0;
  // skip whitespace
  while ((c = getchar()) != EOF && isspace(c));
  if (c == EOF) return make_nil(s);
  buf[i++] = c;
  while (i < 4095 && (c = getchar()) != EOF && c != '\n') buf[i++] = c;
  buf[i] = '\0';
  const char* p = buf;
  return read_expr(s, &p);
}

static scheme_val* prim_eval(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "eval: expected expression"); return NULL; }
  return eval(s, args->pair.car, s->env);
}

static scheme_val* prim_apply(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR || args->pair.cdr->type != T_PAIR) {
    set_err(s, "apply: expected procedure and list");
    return NULL;
  }
  return apply(s, args->pair.car, args->pair.cdr->pair.car);
}

static scheme_val* prim_atan(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "atan: expected number"); return NULL; }
  return scheme_make_num(s, atan(args->pair.car->num));
}

static scheme_val* prim_cos(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "cos: expected number"); return NULL; }
  return scheme_make_num(s, cos(args->pair.car->num));
}

static scheme_val* prim_sin(scheme* s, scheme_val* args) {
  if (!args || args->type != T_PAIR) { set_err(s, "sin: expected number"); return NULL; }
  return scheme_make_num(s, sin(args->pair.car->num));
}

static scheme_val* prim_write(scheme* s, scheme_val* args) {
  if (args && args->type == T_PAIR) {
    write_val(s, args->pair.car, 0);
  }
  return make_nil(s);
}

static scheme_val* prim_exit(scheme* s, scheme_val* args) {
  (void)s; (void)args;
  exit(0);
  return make_nil(s);
}

// ---- Public API ----

scheme* scheme_new(void) {
  scheme* s = (scheme*)calloc(1, sizeof(scheme));
  if (!s) return NULL;
  s->gc_thresh = 100000;
  s->gc_count = 0;

  // initialize environment
  s->env = scheme_cons(s, make_nil(s), make_nil(s));
  if (!s->env) { free(s); return NULL; }

  // define primitives
  struct { const char* name; scheme_cfn fn; } prims[] = {
    {"+", prim_plus},
    {"-", prim_minus},
    {"*", prim_mul},
    {"/", prim_div},
    {"=", prim_eq},
    {"<", prim_lt},
    {">", prim_gt},
    {"<=", prim_lte},
    {">=", prim_gte},
    {"cons", prim_cons},
    {"car", prim_car},
    {"cdr", prim_cdr},
    {"set-car!", prim_set_car},
    {"set-cdr!", prim_set_cdr},
    {"list", prim_list},
    {"display", prim_display},
    {"newline", prim_newline},
    {"not", prim_not},
    {"null?", prim_nullq},
    {"pair?", prim_pairq},
    {"number?", prim_numberq},
    {"symbol?", prim_symbolq},
    {"string?", prim_stringq},
    {"boolean?", prim_boolq},
    {"procedure?", prim_procedureq},
    {"eq?", prim_eqv},
    {"eqv?", prim_eqv},
    {"equal?", prim_equal},
    {"abs", prim_abs},
    {"max", prim_max},
    {"min", prim_min},
    {"modulo", prim_modulo},
    {"remainder", prim_remainder},
    {"floor", prim_floor},
    {"ceiling", prim_ceiling},
    {"expt", prim_expt},
    {"sqrt", prim_sqrt},
    {"length", prim_length},
    {"append", prim_append},
    {"reverse", prim_reverse},
    {"member", prim_member},
    {"assoc", prim_assoc},
    {"map", prim_map},
    {"filter", prim_filter},
    {"for-each", prim_for_each},
    {"number->string", prim_number_to_string},
    {"string->number", prim_string_to_number},
    {"symbol->string", prim_symbol_to_string},
    {"string->symbol", prim_string_to_symbol},
    {"read", prim_read},
    {"eval", prim_eval},
    {"apply", prim_apply},
    {"write", prim_write},
    {"exit", prim_exit},
    {"sin", prim_sin},
    {"cos", prim_cos},
    {"atan", prim_atan},
    {NULL, NULL}
  };

  for (int i = 0; prims[i].name; i++) {
    scheme_val* sym = intern(s, prims[i].name);
    scheme_val* prim = make_prim(s, prims[i].fn, prims[i].name);
    if (s->err[0]) { scheme_free(s); return NULL; }
    env_define(s, &s->env, sym, prim);
    if (s->err[0]) { scheme_free(s); return NULL; }
  }

  s->err[0] = '\0';
  return s;
}

void scheme_free(scheme* s) {
  if (!s) return;
  // free all cells
  scheme_val* v = s->cells;
  while (v) {
    scheme_val* next = v->gc_next;
    if (v->type == T_STR) free(v->str);
    if (v->type == T_SYM) free(v->sym);
    if (v->type == T_PRIM) free(v->prim.name);
    free(v);
    v = next;
  }
  free(s);
}

int scheme_eval(scheme* s, const char* input, scheme_val** result) {
  s->err[0] = '\0';
  const char* p = input;
  scheme_val* exprs = read_exprs(s, &p);
  if (s->err[0]) return -1;
  if (!exprs || exprs->type == T_NIL) {
    *result = make_nil(s);
    return 0;
  }
  s->result = eval_begin(s, exprs, s->env);
  if (s->err[0]) {
    *result = NULL;
    return -1;
  }
  *result = s->result;
  // GC if threshold reached
  if (s->gc_count > s->gc_thresh) {
    gc(s);
  }
  return 0;
}

const char* scheme_error(scheme* s) {
  return s->err;
}

void scheme_define_cfn(scheme* s, const char* name, scheme_cfn fn) {
  s->err[0] = '\0';
  scheme_val* sym = intern(s, name);
  scheme_val* prim = make_prim(s, fn, name);
  if (!s->err[0]) env_define(s, &s->env, sym, prim);
}
