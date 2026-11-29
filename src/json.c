/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
/* A small JSON reader and writer, so the library needs no JSON dependency. */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

typedef struct
{
    const char* s;
    const char* e;
    int         depth;
} P;

static ngj_t* value(P* p);

static void ws(P* p)
{
    while (p->s < p->e && (*p->s == ' ' || *p->s == '\t' || *p->s == '\n' || *p->s == '\r')) {
        p->s++;
    }
}

static int hex4(const char* s, unsigned* out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= (unsigned) (c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= (unsigned) (c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= (unsigned) (c - 'A' + 10);
        } else {
            return 0;
        }
    }
    *out = v;
    return 1;
}

static size_t utf8(unsigned cp, char* o)
{
    if (cp < 0x80) {
        o[0] = (char) cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char) (0xC0 | cp >> 6);
        o[1] = (char) (0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char) (0xE0 | cp >> 12);
        o[1] = (char) (0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char) (0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char) (0xF0 | cp >> 18);
    o[1] = (char) (0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char) (0x80 | ((cp >> 6) & 0x3F));
    o[3] = (char) (0x80 | (cp & 0x3F));
    return 4;
}

/* a string at p->s (on the opening quote), decoded, malloc'd */
static char* string(P* p)
{
    if (p->s >= p->e || *p->s != '"') {
        return NULL;
    }
    p->s++;
    char*  out = malloc((size_t) (p->e - p->s) + 1);
    size_t n   = 0;
    if (out == NULL) {
        return NULL;
    }
    while (p->s < p->e && *p->s != '"') {
        if (*p->s == '\\') {
            p->s++;
            if (p->s >= p->e) {
                break;
            }
            switch (*p->s) {
                case 'n': out[n++] = '\n'; break;
                case 't': out[n++] = '\t'; break;
                case 'r': out[n++] = '\r'; break;
                case 'b': out[n++] = '\b'; break;
                case 'f': out[n++] = '\f'; break;
                case 'u':
                {
                    unsigned cp;
                    if (p->e - p->s < 5 || !hex4(p->s + 1, &cp)) {
                        free(out);
                        return NULL;
                    }
                    p->s += 4;
                    unsigned lo;
                    if (cp >= 0xD800 && cp < 0xDC00 && p->e - p->s >= 7 && p->s[1] == '\\' && p->s[2] == 'u' &&
                        hex4(p->s + 3, &lo) && lo >= 0xDC00 && lo < 0xE000)
                    {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p->s += 6;
                    }
                    n += utf8(cp, out + n);
                    break;
                }
                default: out[n++] = *p->s; break;
            }
            p->s++;
        } else {
            out[n++] = *p->s++;
        }
    }
    if (p->s >= p->e) {
        free(out);
        return NULL;
    }
    p->s++;
    out[n] = '\0';
    return out;
}

static ngj_t* value(P* p)
{
    ws(p);
    if (p->s >= p->e || p->depth > 32) {
        return NULL;
    }
    ngj_t* j = calloc(1, sizeof *j);
    if (j == NULL) {
        return NULL;
    }
    j->raw = p->s;
    char c = *p->s;
    if (c == '"') {
        j->type = NGJ_STR;
        j->str  = string(p);
        if (j->str == NULL) {
            goto fail;
        }
    } else if (c == '{' || c == '[') {
        j->type    = c == '{' ? NGJ_OBJ : NGJ_ARR;
        char close = c == '{' ? '}' : ']';
        p->s++;
        p->depth++;
        ngj_t** tail = &j->child;
        ws(p);
        if (p->s < p->e && *p->s == close) {
            p->s++;
        } else {
            for (;;) {
                char* key = NULL;
                ws(p);
                if (j->type == NGJ_OBJ) {
                    key = string(p);
                    ws(p);
                    if (key == NULL || p->s >= p->e || *p->s != ':') {
                        free(key);
                        goto fail;
                    }
                    p->s++;
                }
                ngj_t* v = value(p);
                if (v == NULL) {
                    free(key);
                    goto fail;
                }
                v->key = key;
                *tail  = v;
                tail   = &v->next;
                ws(p);
                if (p->s < p->e && *p->s == ',') {
                    p->s++;
                    continue;
                }
                if (p->s < p->e && *p->s == close) {
                    p->s++;
                    break;
                }
                goto fail;
            }
        }
        p->depth--;
    } else if (p->e - p->s >= 4 && !strncmp(p->s, "true", 4)) {
        j->type = NGJ_BOOL;
        j->num  = 1;
        p->s += 4;
    } else if (p->e - p->s >= 5 && !strncmp(p->s, "false", 5)) {
        j->type = NGJ_BOOL;
        p->s += 5;
    } else if (p->e - p->s >= 4 && !strncmp(p->s, "null", 4)) {
        p->s += 4;
    } else if (c == '-' || isdigit((unsigned char) c)) {
        char        tmp[64];
        size_t      n = 0;
        while (p->s + n < p->e && n < sizeof tmp - 1 && strchr("+-0123456789.eE", p->s[n])) {
            tmp[n] = p->s[n];
            n++;
        }
        tmp[n]  = '\0';
        j->type = NGJ_NUM;
        j->num  = strtod(tmp, NULL);
        p->s += n;
    } else {
        goto fail;
    }
    j->rawlen = (size_t) (p->s - j->raw);
    return j;
fail:
    ngj_free(j);
    return NULL;
}

ngj_t* ngj_parse(const char* text, size_t len)
{
    if (text == NULL) {
        return NULL;
    }
    P p = {text, text + len, 0};
    return value(&p);
}

void ngj_free(ngj_t* j)
{
    while (j != NULL) {
        ngj_t* next = j->next;
        ngj_free(j->child);
        free(j->str);
        free(j->key);
        free(j);
        j = next;
    }
}

const ngj_t* ngj_get(const ngj_t* obj, const char* key)
{
    if (obj == NULL || obj->type != NGJ_OBJ) {
        return NULL;
    }
    for (const ngj_t* c = obj->child; c != NULL; c = c->next) {
        if (c->key != NULL && !strcmp(c->key, key)) {
            return c;
        }
    }
    return NULL;
}

const char* ngj_str(const ngj_t* obj, const char* key)
{
    const ngj_t* v = ngj_get(obj, key);
    return v != NULL && v->type == NGJ_STR ? v->str : NULL;
}

double ngj_num(const ngj_t* obj, const char* key, double def)
{
    const ngj_t* v = ngj_get(obj, key);
    return v != NULL && v->type == NGJ_NUM ? v->num : def;
}

int ngj_bool(const ngj_t* obj, const char* key, int def)
{
    const ngj_t* v = ngj_get(obj, key);
    return v != NULL && v->type == NGJ_BOOL ? (int) v->num : def;
}

size_t ngj_count(const ngj_t* arr)
{
    size_t n = 0;
    if (arr != NULL && arr->type == NGJ_ARR) {
        for (const ngj_t* c = arr->child; c != NULL; c = c->next) {
            n++;
        }
    }
    return n;
}

const ngj_t* ngj_at(const ngj_t* arr, size_t i)
{
    if (arr == NULL || arr->type != NGJ_ARR) {
        return NULL;
    }
    const ngj_t* c = arr->child;
    while (c != NULL && i-- > 0) {
        c = c->next;
    }
    return c;
}

/* ---- writer ---- */

static void grow(ngjb_t* b, size_t extra)
{
    if (b->len + extra + 1 <= b->cap) {
        return;
    }
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra + 1) {
        cap *= 2;
    }
    char* p = realloc(b->p, cap);
    if (p == NULL) {
        return;
    }
    b->p   = p;
    b->cap = cap;
}

void ngjb_raw(ngjb_t* b, const char* s)
{
    size_t n = strlen(s);
    grow(b, n);
    if (b->cap > b->len + n) {
        memcpy(b->p + b->len, s, n + 1);
        b->len += n;
    }
}

void ngjb_str(ngjb_t* b, const char* s)
{
    ngjb_raw(b, "\"");
    for (; s != NULL && *s; s++) {
        unsigned char c = (unsigned char) *s;
        char          t[8];
        if (c == '"' || c == '\\') {
            t[0] = '\\';
            t[1] = (char) c;
            t[2] = 0;
        } else if (c < 0x20) {
            snprintf(t, sizeof t, "\\u%04x", c);
        } else {
            t[0] = (char) c;
            t[1] = 0;
        }
        ngjb_raw(b, t);
    }
    ngjb_raw(b, "\"");
}

void ngjb_printf(ngjb_t* b, const char* fmt, ...)
{
    char    tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    ngjb_raw(b, tmp);
}

void ngjb_free(ngjb_t* b)
{
    free(b->p);
    memset(b, 0, sizeof *b);
}
