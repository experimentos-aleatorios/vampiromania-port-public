/* Core Blitz3D runtime: BBStr, BBObj intrusive lists & handles, BBArray, __DATA, math. */
#include "vog_port.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ==========================================================================
 * BBStr implementation (clean refcounted/owned dynamic byte strings)
 * ========================================================================== */

static BBStr *bb_str_alloc_raw(int32_t len) {
    if (len < 0) len = 0;
    BBStr *s = (BBStr *)malloc(sizeof(BBStr));
    if (!s) abort();
    s->cap = len + 16;
    s->len = len;
    s->data = (char *)malloc((size_t)s->cap);
    if (!s->data) abort();
    s->data[len] = '\0';
    return s;
}

BBStr *vog_str_from_buf(const char *buf, int32_t len) {
    BBStr *s = bb_str_alloc_raw(len);
    if (buf && len > 0) memcpy(s->data, buf, (size_t)len);
    s->data[len] = '\0';
    return s;
}

BBStr *vog_str_from_cstr(const char *cstr) {
    if (!cstr) return vog_str_from_buf("", 0);
    return vog_str_from_buf(cstr, (int32_t)strlen(cstr));
}

const char *vog_str_cstr(const BBStr *s) {
    return (s && s->data) ? s->data : "";
}

BBStr *__bbStrConst(const char *s) {
    return vog_str_from_cstr(s);
}

BBStr *__bbStrLoad(BBStr **var) {
    if (!var || !*var) return vog_str_from_buf("", 0);
    return vog_str_from_buf((*var)->data, (*var)->len);
}

void __bbStrRelease(BBStr *s) {
    if (!s) return;
    free(s->data);
    free(s);
}

void __bbStrStore(BBStr **var, BBStr *val) {
    if (!var) {
        __bbStrRelease(val);
        return;
    }
    if (*var == val) return;
    __bbStrRelease(*var);
    *var = val ? val : vog_str_from_buf("", 0);
}

BBStr *__bbStrConcat(BBStr *a, BBStr *b) {
    int32_t la = a ? a->len : 0;
    int32_t lb = b ? b->len : 0;
    BBStr *r = bb_str_alloc_raw(la + lb);
    if (la > 0) memcpy(r->data, a->data, (size_t)la);
    if (lb > 0) memcpy(r->data + la, b->data, (size_t)lb);
    r->data[la + lb] = '\0';
    __bbStrRelease(a);
    __bbStrRelease(b);
    return r;
}

int32_t __bbStrCompare(BBStr *a, BBStr *b) {
    int32_t la = a ? a->len : 0;
    int32_t lb = b ? b->len : 0;
    const unsigned char *da = (const unsigned char *)(a && a->data ? a->data : "");
    const unsigned char *db = (const unsigned char *)(b && b->data ? b->data : "");
    int32_t m = la < lb ? la : lb;
    int cmp = 0;
    for (int32_t i = 0; i < m; i++) {
        if (da[i] != db[i]) {
            cmp = (int)da[i] - (int)db[i];
            break;
        }
    }
    if (cmp == 0) cmp = (la < lb) ? -1 : (la > lb ? 1 : 0);
    __bbStrRelease(a);
    __bbStrRelease(b);
    return cmp;
}

BBStr *__bbStrFromInt(int32_t x) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%d", x);
    return vog_str_from_buf(buf, n);
}

BBStr *__bbStrFromFloat(float x) {
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%.7g", (double)x);
    return vog_str_from_buf(buf, n);
}

int32_t __bbStrToInt(BBStr *s) {
    int32_t r = 0;
    if (s && s->data) r = (int32_t)strtol(s->data, NULL, 10);
    __bbStrRelease(s);
    return r;
}

float __bbStrToFloat(BBStr *s) {
    float r = 0.0f;
    if (s && s->data) r = (float)strtod(s->data, NULL);
    __bbStrRelease(s);
    return r;
}

/* ==========================================================================
 * BBObj circular doubly-linked lists, reference counting, and 32-bit Handles
 * ========================================================================== */

/* Exact byte sizes for all 87 generated Blitz3D Type structs (resolved by name). */
typedef struct TypeSizeEntry {
    const char *name;
    size_t sz;
} TypeSizeEntry;

#define TS(t) { #t, sizeof(struct t) }
static const TypeSizeEntry g_type_sizes[] = {
    TS(_tgameskeleton), TS(_ttangles), TS(_ttparticle_range), TS(_ttparticle_color),
    TS(_ttparticle_vector), TS(_ttparticle_def), TS(_ttparticle), TS(_ttemitter),
    TS(_tgmesh), TS(_tgentfield), TS(_tgentframe), TS(_tgentity),
    TS(_tgenv), TS(_tglworld), TS(_tguid8), TS(_tguid16),
    TS(_tguid32), TS(_tuntweenparams), TS(_tphrase), TS(_tsoundgroup),
    TS(_tsoundparams), TS(_tsound), TS(_tsoundchannel), TS(_thqimage),
    TS(_thqsound), TS(_thqtext), TS(_tmapsound), TS(_tgentusr),
    TS(_ttplayer_spawn), TS(_ttfunc_skyplane), TS(_ttparticle_emitter), TS(_tttrigger_touch),
    TS(_ttmana_fountain), TS(_ttfunc_animate), TS(_ttmessage), TS(_ttfunc_item),
    TS(_ttfunc_button), TS(_ttmonster_eyes), TS(_ttfunc_changelevel), TS(_ttfunc_waterplane),
    TS(_ttfunc_sound), TS(_tttrigger_hurt), TS(_ttmonster_spitplant), TS(_ttmonster_magictree),
    TS(_ttfunc_looserocks), TS(_ttfunc_keyfit), TS(_ttmonster_ghost), TS(_ttmonster_zombie),
    TS(_tttrigger_count), TS(_ttfunc_coltype), TS(_ttmonster_vlad), TS(_ttpath_point),
    TS(_twaypoint), TS(_ttfunc_env), TS(_ttfunc_glass), TS(_ttfunc_portal),
    TS(_ttmonster_batdemon), TS(_ttfunc_endgame), TS(_tttrigger_spawnlevel), TS(_tavataraction),
    TS(_tavatar), TS(_tplayer), TS(_tmanabolt), TS(_tfirebolt),
    TS(_tspitslime), TS(_tfallingrock), TS(_tfireball), TS(_thomingbat),
    TS(_tgame), TS(_tscrmessage), TS(_tinterface), TS(_ttsavegame),
    TS(_ttscrolltext), TS(_ttscrollsets), TS(_ttvideocardlist), TS(_ttvideomodelist),
    TS(_ttmenuinfo), TS(_ttmenuroot), TS(_ttmenuimage), TS(_ttmenubutton),
    TS(_ttmenucheckbox), TS(_ttmenuprogressbar), TS(_ttmenuitembox), TS(_ttcreditsimage),
    TS(_tresources), TS(_tvcr), TS(_tcontrols),
};
#undef TS

static size_t bb_type_struct_size(const BBObjType *t) {
    if (!t || !t->name) return sizeof(BBObj) + 256;
    for (size_t i = 0; i < sizeof(g_type_sizes) / sizeof(g_type_sizes[0]); i++) {
        if (strcmp(g_type_sizes[i].name, t->name) == 0) {
            return g_type_sizes[i].sz;
        }
    }
    return sizeof(BBObj) + (size_t)t->field_cnt * 16;
}

static void bb_type_ensure_init(BBObjType *t) {
    if (!t) return;
    if (t->used.next == NULL) {
        t->used.next = &t->used;
        t->used.prev = &t->used;
        t->used.type = t;
    }
    if (t->free_list.next == NULL) {
        t->free_list.next = &t->free_list;
        t->free_list.prev = &t->free_list;
        t->free_list.type = t;
    }
}

/* 64-bit safe 32-bit handle table for __bbObjToHandle / __bbObjFromHandle */
#define MAX_OBJ_HANDLES 65536
static BBObj *g_obj_handles[MAX_OBJ_HANDLES];
static int32_t g_next_obj_handle = 1;

static int32_t obj_assign_handle(BBObj *o) {
    if (!o) return 0;
    for (int32_t i = 1; i < g_next_obj_handle; i++) {
        if (g_obj_handles[i] == o) return i;
    }
    for (int32_t tries = 0; tries < MAX_OBJ_HANDLES - 1; tries++) {
        int32_t idx = g_next_obj_handle++;
        if (g_next_obj_handle >= MAX_OBJ_HANDLES) g_next_obj_handle = 1;
        if (g_obj_handles[idx] == NULL) {
            g_obj_handles[idx] = o;
            return idx;
        }
    }
    return 0;
}

static void obj_clear_handle(BBObj *o) {
    if (!o) return;
    for (int32_t i = 1; i < MAX_OBJ_HANDLES; i++) {
        if (g_obj_handles[i] == o) {
            g_obj_handles[i] = NULL;
            return;
        }
    }
}

static void obj_insert_after(BBObj *o, BBObj *after) {
    o->prev = after;
    o->next = after->next;
    after->next->prev = o;
    after->next = o;
}

/* Note: In Blitz3D, deleting an object unlinks it from `used` (and sets fields=NULL/marked deleted)
 * while variables holding references still keep valid pointers until overwritten/released! */
static bool obj_is_alive(const BBObj *o) {
    return o != NULL && o->fields != NULL;
}

BBObj *__bbObjNew(BBObjType *type) {
    bb_type_ensure_init(type);
    size_t sz = bb_type_struct_size(type);
    BBObj *o = (BBObj *)calloc(1, sz);
    if (!o) abort();
    o->fields = (void *)((char *)o + sizeof(BBObj));
    o->type = type;
    o->ref_cnt = 1; /* lifetime reference owned by the type's used list */
    obj_insert_after(o, type->used.prev);
    return o;
}

/* Active For-Each iterator stack so deleting ANY object mid-loop never leaves a dangling next pointer! */
#define MAX_ACTIVE_ITERS 32
static BBObj **g_active_iters[MAX_ACTIVE_ITERS];
static BBObj  *g_active_next[MAX_ACTIVE_ITERS];
static int     g_active_iter_cnt = 0;

static void iter_on_delete(BBObj *o) {
    for (int i = 0; i < g_active_iter_cnt; i++) {
        if (g_active_next[i] == o) {
            g_active_next[i] = o->next;
        }
    }
}

void __bbObjDelete(BBObj *o) {
    if (!obj_is_alive(o)) return;
    iter_on_delete(o);
    obj_clear_handle(o);
    /* Mark deleted and unlink from active list (preserving next pointer for EachNext!) */
    BBObj *prev_n = o->prev;
    BBObj *next_n = o->next;
    if (prev_n) prev_n->next = next_n;
    if (next_n) next_n->prev = prev_n;
    /* Keep o->next pointing to next_n so For Each loops deleting current item advance cleanly! */
    o->prev = NULL;
    o->fields = NULL;
    o->ref_cnt--;
    if (o->ref_cnt <= 0) {
        free(o);
    }
}

void __bbObjRelease(BBObj *o) {
    if (!o) return;
    o->ref_cnt--;
    if (o->ref_cnt <= 0 && o->fields == NULL) {
        free(o);
    }
}

void __bbObjStore(void *var_addr, BBObj *val) {
    if (!var_addr) return;
    BBObj **slot = (BBObj **)var_addr;
    if (val && !obj_is_alive(val)) val = NULL;
    if (val) val->ref_cnt++;
    BBObj *old = *slot;
    *slot = val;
    if (old) __bbObjRelease(old);
}

int32_t __bbObjCompare(BBObj *a, BBObj *b) {
    if (!obj_is_alive(a)) a = NULL;
    if (!obj_is_alive(b)) b = NULL;
    return (a == b) ? 0 : 1;
}

BBObj *__bbObjFirst(BBObjType *type) {
    bb_type_ensure_init(type);
    BBObj *o = type->used.next;
    return (o == &type->used) ? NULL : o;
}

BBObj *__bbObjLast(BBObjType *type) {
    bb_type_ensure_init(type);
    BBObj *o = type->used.prev;
    return (o == &type->used) ? NULL : o;
}

BBObj *__bbObjNext(BBObj *o) {
    if (!o || !o->type) return NULL;
    BBObj *n = o->next;
    while (n && n != &o->type->used && !obj_is_alive(n)) {
        n = n->next;
    }
    return (!n || n == &o->type->used) ? NULL : n;
}

int32_t __bbObjEachFirst(void *var_addr, BBObjType *type) {
    BBObj *first = __bbObjFirst(type);
    __bbObjStore(var_addr, first);
    if (first && g_active_iter_cnt < MAX_ACTIVE_ITERS) {
        int slot = -1;
        for (int i = 0; i < g_active_iter_cnt; i++) {
            if (g_active_iters[i] == (BBObj **)var_addr) { slot = i; break; }
        }
        if (slot < 0) slot = g_active_iter_cnt++;
        g_active_iters[slot] = (BBObj **)var_addr;
        g_active_next[slot] = first->next;
    }
    return first ? 1 : 0;
}

int32_t __bbObjEachNext(void *var_addr) {
    if (!var_addr) return 0;
    BBObj **slot_ptr = (BBObj **)var_addr;
    BBObj *cur = *slot_ptr;
    int islot = -1;
    for (int i = 0; i < g_active_iter_cnt; i++) {
        if (g_active_iters[i] == slot_ptr) { islot = i; break; }
    }
    if (!cur || !cur->type) {
        if (islot >= 0) {
            g_active_iters[islot] = g_active_iters[g_active_iter_cnt - 1];
            g_active_next[islot] = g_active_next[g_active_iter_cnt - 1];
            g_active_iter_cnt--;
        }
        __bbObjStore(var_addr, NULL);
        return 0;
    }
    BBObj *n = (islot >= 0) ? g_active_next[islot] : cur->next;
    while (n && n != &cur->type->used && !obj_is_alive(n)) {
        n = n->next;
    }
    if (!n || n == &cur->type->used) {
        if (islot >= 0) {
            g_active_iters[islot] = g_active_iters[g_active_iter_cnt - 1];
            g_active_next[islot] = g_active_next[g_active_iter_cnt - 1];
            g_active_iter_cnt--;
        }
        __bbObjStore(var_addr, NULL);
        return 0;
    }
    if (islot >= 0) g_active_next[islot] = n->next;
    __bbObjStore(var_addr, n);
    return 1;
}

int32_t __bbObjToHandle(BBObj *o) {
    if (!obj_is_alive(o)) return 0;
    return obj_assign_handle(o);
}

BBObj *__bbObjFromHandle(int32_t handle, BBObjType *type) {
    if (handle <= 0 || handle >= MAX_OBJ_HANDLES) return NULL;
    BBObj *o = g_obj_handles[handle];
    if (!obj_is_alive(o)) return NULL;
    if (type && o->type != type) return NULL;
    return o;
}

/* ==========================================================================
 * BBArray & BBVec
 * ========================================================================== */

static size_t bb_elem_size(int32_t tag) {
    if (tag == 3 || tag == 4 || tag == 5) return sizeof(void *);
    return sizeof(int32_t);
}

void __bbUndimArray(BBArray *arr) {
    if (!arr || !arr->data) return;
    if (arr->elem_tag == 3 || arr->elem_tag == 4) {
        int32_t count = arr->scales[0] + 1;
        BBStr **sp = (BBStr **)arr->data;
        for (int32_t i = 0; i < count; i++) {
            __bbStrRelease(sp[i]);
        }
    }
    free(arr->data);
    arr->data = NULL;
}

void __bbDimArray(BBArray *arr) {
    if (!arr) return;
    int32_t count = arr->scales[0] + 1;
    if (count < 1) count = 1;
    arr->data = calloc((size_t)count, bb_elem_size(arr->elem_tag));
    if (!arr->data) abort();
}

void *__bbVecAlloc(BBVecType *type) {
    int32_t sz = type ? type->size + 1 : 1;
    return calloc((size_t)sz, sizeof(void *));
}

void __bbVecFree(void *vec, BBVecType *type) {
    (void)type;
    free(vec);
}

/* ==========================================================================
 * __DATA Read / Restore
 * ========================================================================== */

static const BBDataItem *g_data_ptr = &bb_data_table[0];

void __bbRestore(const BBDataItem *data) {
    g_data_ptr = data ? data : &bb_data_table[0];
}

int32_t __bbReadInt(void) {
    if (!g_data_ptr || g_data_ptr->tag == BB_DATA_END) return 0;
    const BBDataItem *it = g_data_ptr++;
    if (it->tag == BB_DATA_INT) return it->i;
    if (it->tag == BB_DATA_FLT) return (int32_t)it->f;
    if (it->tag == BB_DATA_STR && it->s) return (int32_t)strtol(it->s, NULL, 10);
    return 0;
}

BBStr *__bbReadStr(void) {
    if (!g_data_ptr || g_data_ptr->tag == BB_DATA_END) return vog_str_from_buf("", 0);
    const BBDataItem *it = g_data_ptr++;
    if (it->tag == BB_DATA_STR) return vog_str_from_cstr(it->s);
    if (it->tag == BB_DATA_INT) return __bbStrFromInt(it->i);
    if (it->tag == BB_DATA_FLT) return __bbStrFromFloat(it->f);
    return vog_str_from_buf("", 0);
}

/* ==========================================================================
 * Core Math Helpers (__bb*)
 * ========================================================================== */

float __bbFAbs(float x) { return fabsf(x); }
float __bbFPow(float x, float y) { return powf(x, y); }
float __bbFSgn(float x) { return (x > 0.0f) ? 1.0f : (x < 0.0f ? -1.0f : 0.0f); }
int32_t __bbMod(int32_t a, int32_t b) { return (b != 0) ? (a % b) : 0; }

/* ==========================================================================
 * Core Lifecycle
 * ========================================================================== */

static bool g_quit_requested = false;
static int g_quit_code = 0;

void vog_core_init(void) {
    memset(g_obj_handles, 0, sizeof(g_obj_handles));
    g_next_obj_handle = 1;
    g_active_iter_cnt = 0;
    g_data_ptr = &bb_data_table[0];
    g_quit_requested = false;
    g_quit_code = 0;
}

void vog_core_shutdown(void) {
    /* Cleanup handled by OS on exit */
}

void vog_request_quit(int exit_code) {
    g_quit_requested = true;
    g_quit_code = exit_code;
}

bool vog_should_quit(void) {
    return g_quit_requested;
}
