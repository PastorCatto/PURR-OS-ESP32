/*
 * purr_shell_ctype.h - character classes for a loadable shell (purrstrap includes it in front of every C source of a shell package).
 *
 * newlib's isdigit() and friends are macros that read the OS's table at `_ctype_ + 1`. A shell reaches the OS by name and the loader can only write a name's own
 * address, not an address a few bytes into it, so a shell that used them crashed. These are the same answers for the "C" locale, the only one the OS has, worked
 * out in the shell itself. purrstrap also refuses any other use of an OS name with an offset.
 */
#pragma once
#ifndef __ASSEMBLER__
#include <ctype.h>

static inline int purr_ct_upper(int c)  { return c >= 'A' && c <= 'Z'; }
static inline int purr_ct_lower(int c)  { return c >= 'a' && c <= 'z'; }
static inline int purr_ct_alpha(int c)  { return purr_ct_upper(c) || purr_ct_lower(c); }
static inline int purr_ct_digit(int c)  { return c >= '0' && c <= '9'; }
static inline int purr_ct_alnum(int c)  { return purr_ct_alpha(c) || purr_ct_digit(c); }
static inline int purr_ct_xdigit(int c) { return purr_ct_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int purr_ct_space(int c)  { return c == ' ' || (c >= '\t' && c <= '\r'); }
static inline int purr_ct_blank(int c)  { return c == ' ' || c == '\t'; }
static inline int purr_ct_cntrl(int c)  { return (c >= 0 && c < 0x20) || c == 0x7f; }
static inline int purr_ct_print(int c)  { return c >= 0x20 && c < 0x7f; }
static inline int purr_ct_graph(int c)  { return c > 0x20 && c < 0x7f; }
static inline int purr_ct_punct(int c)  { return purr_ct_graph(c) && !purr_ct_alnum(c); }

#undef isalpha
#undef isupper
#undef islower
#undef isdigit
#undef isxdigit
#undef isspace
#undef ispunct
#undef isalnum
#undef isprint
#undef isgraph
#undef iscntrl
#undef isblank
#define isalpha(c)  purr_ct_alpha(c)
#define isupper(c)  purr_ct_upper(c)
#define islower(c)  purr_ct_lower(c)
#define isdigit(c)  purr_ct_digit(c)
#define isxdigit(c) purr_ct_xdigit(c)
#define isspace(c)  purr_ct_space(c)
#define ispunct(c)  purr_ct_punct(c)
#define isalnum(c)  purr_ct_alnum(c)
#define isprint(c)  purr_ct_print(c)
#define isgraph(c)  purr_ct_graph(c)
#define iscntrl(c)  purr_ct_cntrl(c)
#define isblank(c)  purr_ct_blank(c)
#endif
