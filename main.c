#include "scheme.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

static void repl(void) {
  scheme* s = scheme_new();
  if (!s) { fprintf(stderr, "failed to create Scheme\n"); exit(1); }

  char buf[65536];
  int pos = 0;
  int bal = 0;
  int tty = isatty(0);

  if (tty) {
    fprintf(stderr, "embscheme v0.1 -- minimalist embeddable Scheme\n");
    fprintf(stderr, "Type (exit) to quit.\n\n");
  }

  while (1) {
    if (tty) fprintf(stderr, bal <= 0 ? "> " : ". ");
    if (!fgets(buf + pos, sizeof(buf) - pos, stdin)) break;

    for (char* p = buf + pos; *p; p++) {
      if (*p == '(') bal++;
      if (*p == ')') bal--;
    }
    pos += strlen(buf + pos);

    if (bal > 0) continue;

    int has_expr = 0;
    for (int i = 0; buf[i] && !has_expr; i++) {
      char c = buf[i];
      if (c == ';') { while (buf[i] && buf[i] != '\n') i++; }
      else if (c != ' ' && c != '\t' && c != '\n') has_expr = 1;
    }

    scheme_val* result = NULL;
    if (has_expr) {
      if (scheme_eval(s, buf, &result) != 0) {
        printf("error: %s\n", scheme_error(s));
      } else {
        scheme_write(s, result);
        printf("\n");
      }
    }

    pos = 0;
    bal = 0;
    buf[0] = '\0';
  }

  if (pos > 0 && tty) {
    fprintf(stderr, "\n");
  }

  scheme_free(s);
}

int main(void) {
  repl();
  return 0;
}
