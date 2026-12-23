#ifndef PURR_SHIM_STDLIB_H
#define PURR_SHIM_STDLIB_H
#include <stddef.h>
void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
void free(void *p);
int abs(int v);
long labs(long v);
int atoi(const char *s);
long strtol(const char *s, char **end, int base);
double atof(const char *s);
char *getenv(const char *name);
int system(const char *cmd);
void exit(int code);                  /* returns for 0: the app closes after the frame (purr_libc.c) */
_Noreturn void abort(void);
#endif
