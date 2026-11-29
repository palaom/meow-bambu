#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include "json_lite.h"

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static jnode *node_new(jtype_t t)
{
    jnode *n = calloc(1, sizeof(jnode));
    if (n) n->type = t;
    return n;
}

void jfree(jnode *n)
{
    while (n) {
        jnode *nx = n->next;
        jfree(n->child);
        free(n->key);
        free(n->s);
        free(n);
        n = nx;
    }
}

static void utf8_from_uint(char **out, unsigned cp)
{
    if (cp < 0x80) { *(*out)++ = (char)cp; }
    else if (cp < 0x800) {
        *(*out)++ = (char)(0xC0 | (cp >> 6));
        *(*out)++ = (char)(0x80 | (cp & 0x3F));
    } else {
        *(*out)++ = (char)(0xE0 | (cp >> 12));
        *(*out)++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *(*out)++ = (char)(0x80 | (cp & 0x3F));
    }
}

/* 解析字符串，要求 *pp 指向开引号 */
static char *parse_string(const char **pp)
{
    const char *p = *pp;
    if (*p != '"') return NULL;
    p++;
    /* 一遍扫出长度上限：源串不会超过剩余长度 */
    size_t cap = 0;
    const char *q = p;
    while (*q && *q != '"') { if (*q == '\\' && q[1]) q++; q++; cap++; }
    char *buf = malloc(cap + 1);
    if (!buf) return NULL;
    char *o = buf;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': *o++ = '\n'; break;
            case 't': *o++ = '\t'; break;
            case 'r': *o++ = '\r'; break;
            case 'b': *o++ = '\b'; break;
            case 'f': *o++ = '\f'; break;
            case 'u': {
                unsigned cp = 0;
                for (int i = 1; i <= 4 && p[i]; i++) {
                    char c = p[i];
                    cp = cp * 16 + (unsigned)(isdigit((int)c) ? c - '0'
                           : (tolower((int)c) - 'a' + 10));
                }
                p += 4;
                utf8_from_uint(&o, cp);
                break;
            }
            default: *o++ = *p; break;
            }
            p++;
        } else {
            *o++ = *p++;
        }
    }
    *o = 0;
    if (*p == '"') p++;
    *pp = p;
    return buf;
}

static jnode *parse_value(const char **pp, int depth)
{
    if (depth > 24) return NULL;
    const char *p = skip_ws(*pp);
    jnode *n = NULL;

    if (*p == '{') {
        p = skip_ws(p + 1);
        n = node_new(JOBJ);
        if (!n) return NULL;
        jnode **tail = &n->child;
        while (*p && *p != '}') {
            if (*p != '"') break;
            char *k = parse_string(&p);
            if (!k) break;
            p = skip_ws(p);
            if (*p != ':') { free(k); break; }
            p = skip_ws(p + 1);
            jnode *v = parse_value(&p, depth + 1);
            if (!v) { free(k); break; }
            v->key = k;
            *tail = v;
            tail = &v->next;
            p = skip_ws(p);
            if (*p == ',') p = skip_ws(p + 1);
        }
        if (*p == '}') p++;
        *pp = p;
        return n;
    }
    if (*p == '[') {
        p = skip_ws(p + 1);
        n = node_new(JARR);
        if (!n) return NULL;
        jnode **tail = &n->child;
        while (*p && *p != ']') {
            jnode *v = parse_value(&p, depth + 1);
            if (!v) break;
            *tail = v;
            tail = &v->next;
            p = skip_ws(p);
            if (*p == ',') p = skip_ws(p + 1);
        }
        if (*p == ']') p++;
        *pp = p;
        return n;
    }
    if (*p == '"') {
        char *s = parse_string(&p);
        n = node_new(JSTR);
        if (!n) { free(s); return NULL; }
        n->s = s;
        *pp = p;
        return n;
    }
    if (!strncmp(p, "true", 4))  { n = node_new(JBOOL); if (n) n->num = 1; *pp = p + 4; return n; }
    if (!strncmp(p, "false", 5)) { n = node_new(JBOOL); *pp = p + 5; return n; }
    if (!strncmp(p, "null", 4))  { n = node_new(JNULL); *pp = p + 4; return n; }
    if (*p == '-' || isdigit((int)*p)) {
        char tmp[40];
        int i = 0;
        while ((*p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E' || isdigit((int)*p))
               && i < 39) tmp[i++] = *p++;
        tmp[i] = 0;
        n = node_new(JNUM);
        if (!n) return NULL;
        n->num = strtod(tmp, NULL);
        *pp = p;
        return n;
    }
    /* 解析失败：跳过未知字符，返回 NULL 由上层终止 */
    return NULL;
}

jnode *jparse(const char *buf, int len)
{
    if (!buf || len <= 0) return NULL;
    /* 报文是定长缓冲，必须在 len 处截断：临时拷一份并补 '\0' */
    char *copy = malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, buf, len);
    copy[len] = 0;
    const char *p = copy;
    jnode *root = parse_value(&p, 0);
    free(copy);
    return root;
}

jnode *jget(const jnode *obj, const char *key)
{
    if (!obj || (obj->type != JOBJ)) return NULL;
    for (jnode *c = obj->child; c; c = c->next)
        if (c->key && !strcmp(c->key, key)) return c;
    return NULL;
}

static jnode *clone_list(const jnode *n);

jnode *jclone(const jnode *n)
{
    if (!n) return NULL;
    jnode *o = node_new(n->type);
    if (!o) return NULL;
    o->num = n->num;
    if (n->key) { o->key = malloc(strlen(n->key) + 1); if (o->key) strcpy(o->key, n->key); }
    if (n->s)   { o->s = malloc(strlen(n->s) + 1);     if (o->s)   strcpy(o->s, n->s); }
    o->child = clone_list(n->child);   /* 子链必须整串复制，否则兄弟成员会丢 */
    o->next = NULL;
    /* next 由调用方串起来 */
    return o;
}

/* 复制同级的整串（jclone 只复一份，next 在这里补） */
static jnode *clone_list(const jnode *n)
{
    jnode *head = NULL, *tail = NULL;
    for (const jnode *c = n; c; c = c->next) {
        jnode *d = jclone(c);
        if (!d) break;
        if (!head) head = d; else tail->next = d;
        tail = d;
    }
    return head;
}

static bool in_list(const char *key, const char *const *wl)
{
    for (const char *const *w = wl; *w; w++)
        if (!strcmp(key, *w)) return true;
    return false;
}

void jmerge_into(jnode *dst, const jnode *src, const char *const *whitelist)
{
    if (!dst || !src || dst->type != JOBJ || src->type != JOBJ) return;
    for (const jnode *s = src->child; s; s = s->next) {
        if (!s->key) continue;
        if (whitelist && !in_list(s->key, whitelist)) continue;
        jnode *old = jget(dst, s->key);
        if (!old || old->type != s->type) {
            jnode *c = jclone(s);
            if (!c) continue;
            if (old) {
                /* 替换整棵子树：先摘链，再释放 */
                jnode **pp = &dst->child;
                while (*pp && *pp != old) pp = &(*pp)->next;
                if (*pp) { jnode *rest = old->next; *pp = rest; old->next = NULL; }
                jfree(old);
            } else {
                jnode **pp = &dst->child;
                while (*pp) pp = &(*pp)->next;
                *pp = NULL;
            }
            /* 链到 dst->child 末尾 */
            jnode **tail = &dst->child;
            while (*tail) tail = &(*tail)->next;
            *tail = c;
        } else if (s->type == JOBJ && old->type == JOBJ) {
            jmerge_into(old, s, NULL);   /* 对象内部不再过滤：白名单只作用在顶层 */
        } else if (s->type == JARR) {
            /* 数组整块替换 */
            jfree(old->child);
            old->child = clone_list(s->child);
        } else if (s->type == JSTR) {
            free(old->s);
            old->s = s->s ? strdup(s->s) : NULL;
        } else {
            old->num = s->num;
        }
    }
}

/* 搬移合并：把 src 的白名单子节点直接摘到 dst，不克隆，适合整帧解析后立即释放 src */
void jmove_into(jnode *dst, jnode *src, const char *const *whitelist)
{
    if (!dst || !src || dst->type != JOBJ || src->type != JOBJ) return;
    jnode *s = src->child, *prev = NULL;
    while (s) {
        jnode *next = s->next;
        if (!s->key || (whitelist && !in_list(s->key, whitelist))) { prev = s; s = next; continue; }
        jnode *old = jget(dst, s->key);

        /* 标量：直接赋值，原节点仍归 src 释放 */
        if (old && old->type == s->type &&
            (s->type == JNUM || s->type == JSTR || s->type == JBOOL || s->type == JNULL)) {
            if (s->type == JSTR) { free(old->s); old->s = s->s; s->s = NULL; }
            else old->num = s->num;
            prev = s; s = next; continue;
        }

        /* 复杂节点：从 src 摘下，替换 dst 同名节点 */
        if (prev) prev->next = next; else src->child = next;
        s->next = NULL;
        if (old) {
            jnode **pp = &dst->child;
            while (*pp && *pp != old) pp = &(*pp)->next;
            if (*pp) { jnode *rest = old->next; *pp = rest; old->next = NULL; }
            jfree(old);
        }
        jnode **tail = &dst->child;
        while (*tail) tail = &(*tail)->next;
        *tail = s;
        s = next;   /* prev 保持不变 */
    }
}
