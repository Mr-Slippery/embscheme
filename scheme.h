#ifndef SCHEME_H
#define SCHEME_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct scheme scheme;
typedef struct scheme_val scheme_val;

scheme* scheme_new(void);
void scheme_free(scheme* s);

int scheme_eval(scheme* s, const char* input, scheme_val** result);
const char* scheme_error(scheme* s);

const char* scheme_str(scheme* s, scheme_val* v);
void scheme_write(scheme* s, scheme_val* v);

int scheme_is_null(scheme_val* v);
int scheme_is_bool(scheme_val* v);
int scheme_is_number(scheme_val* v);
int scheme_is_symbol(scheme_val* v);
int scheme_is_string(scheme_val* v);
int scheme_is_pair(scheme_val* v);
int scheme_is_procedure(scheme_val* v);

int scheme_bool_val(scheme_val* v);
double scheme_num_val(scheme_val* v);
const char* scheme_sym_name(scheme_val* v);
const char* scheme_str_val(scheme_val* v);
scheme_val* scheme_car(scheme_val* v);
scheme_val* scheme_cdr(scheme_val* v);

typedef scheme_val* (*scheme_cfn)(scheme* s, scheme_val* args);
void scheme_define_cfn(scheme* s, const char* name, scheme_cfn fn);

scheme_val* scheme_make_num(scheme* s, double n);
scheme_val* scheme_make_bool(scheme* s, int b);
scheme_val* scheme_make_str(scheme* s, const char* str);
scheme_val* scheme_make_sym(scheme* s, const char* name);
scheme_val* scheme_cons(scheme* s, scheme_val* a, scheme_val* d);

#ifdef __cplusplus
}
#endif

#endif
