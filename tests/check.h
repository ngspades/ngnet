/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef NGNET_TEST_CHECK_H
#define NGNET_TEST_CHECK_H
#include <stdio.h>
#include <stdlib.h>
static int failures;
#define CHECK(cond) do { if(!(cond)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while(0)
#define CHECK_STR(a, b) do { const char* _a = (a); const char* _b = (b); if(!_a || !_b || strcmp(_a, _b)) { fprintf(stderr, "%s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, _a ? _a : "(null)", _b ? _b : "(null)"); failures++; } } while(0)
#define DONE() do { if(failures) { fprintf(stderr, "%d failure(s)\n", failures); return 1; } printf("ok\n"); return 0; } while(0)
#endif
