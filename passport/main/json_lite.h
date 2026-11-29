/* 极简 JSON DOM：只为解析拓竹 MQTT 报文（对象/数组/字符串/数字/布尔/null）。
 * IDF v6.1 已不带 cJSON，外网拉取受限，故自带一份 ~200 行的解析器。 */
#pragma once
#include <stdbool.h>

typedef enum { JNULL = 0, JBOOL, JNUM, JSTR, JARR, JOBJ } jtype_t;

typedef struct jnode {
    jtype_t type;
    char  *key;              /* 对象成员名；数组元素为 NULL */
    char  *s;                /* JSTR */
    double num;              /* JNUM / JBOOL */
    struct jnode *child;     /* 首个子节点 */
    struct jnode *next;      /* 同级下一个 */
} jnode;

jnode *jparse(const char *buf, int len);
jnode *jget(const jnode *obj, const char *key);
void   jfree(jnode *n);
jnode *jclone(const jnode *n);

/* 只把白名单里的键合并进 dst（对象递归、数组整块替换、标量覆盖） */
void    jmerge_into(jnode *dst, const jnode *src, const char *const *whitelist);
void    jmove_into(jnode *dst, jnode *src, const char *const *whitelist);
