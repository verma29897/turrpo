/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "container.h"

/* ---- freestanding string helpers (no libc in the kernel build) ---- */

static int c_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void c_strcpy(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0;
    if (cap == 0) return;
    if (src)
        for (; i < cap - 1 && src[i]; ++i)
            dst[i] = src[i];
    dst[i] = '\0';
}

const char *svc_strerror(enum svc_result r)
{
    switch (r) {
    case SVC_OK:          return "ok";
    case SVC_ERR_PARAM:   return "invalid parameter";
    case SVC_ERR_NOSPACE: return "manager full";
    case SVC_ERR_EXISTS:  return "name already exists";
    case SVC_ERR_NOTFOUND:return "container not found";
    case SVC_ERR_STATE:   return "illegal state transition";
    case SVC_ERR_DEP:     return "dependency unsatisfied";
    case SVC_ERR_QUOTA:   return "resource quota exceeded";
    }
    return "unknown";
}

void svc_init(struct service_manager *sm, struct cap_registry *reg)
{
    if (!sm) return;
    sm->reg = reg;
    for (unsigned i = 0; i < CONTAINER_MAX; ++i) {
        struct container *c = &sm->containers[i];
        c->name[0] = '\0';
        c->id = (int)i;
        c->state = CONTAINER_FREE;
        c->policy = RESTART_NEVER;
        c->depends_on = -1;
        for (unsigned k = 0; k < RES_KIND_COUNT; ++k) {
            c->limits.max[k] = RES_UNLIMITED;
            c->usage.cur[k] = 0;
        }
        c->start_count = 0;
        c->restart_count = 0;
        cap_space_init(&c->cspace, reg);
    }
    sm->count = 0;
    sm->starts = 0;
    sm->stops = 0;
    sm->restarts = 0;
    sm->quota_denials = 0;
}

struct container *svc_get(struct service_manager *sm, int id)
{
    if (!sm || id < 0 || (unsigned)id >= sm->count)
        return 0;
    struct container *c = &sm->containers[id];
    return c->state == CONTAINER_FREE ? 0 : c;
}

struct container *svc_find(struct service_manager *sm, const char *name)
{
    if (!sm || !name) return 0;
    for (unsigned i = 0; i < sm->count; ++i) {
        struct container *c = &sm->containers[i];
        if (c->state != CONTAINER_FREE && c_streq(c->name, name))
            return c;
    }
    return 0;
}

unsigned svc_running_count(const struct service_manager *sm)
{
    if (!sm) return 0;
    unsigned n = 0;
    for (unsigned i = 0; i < sm->count; ++i)
        if (sm->containers[i].state == CONTAINER_RUNNING)
            n++;
    return n;
}

int svc_create(struct service_manager *sm, const char *name,
               const struct res_limits *limits, enum restart_policy policy,
               int depends_on)
{
    if (!sm || !name || name[0] == '\0')
        return -1;
    if (svc_find(sm, name))
        return -1;
    /* A named dependency must already exist. */
    if (depends_on >= 0 && !svc_get(sm, depends_on))
        return -1;

    /* Reuse a freed slot first, else extend the high-water mark. */
    struct container *c = 0;
    for (unsigned i = 0; i < sm->count; ++i) {
        if (sm->containers[i].state == CONTAINER_FREE) { c = &sm->containers[i]; break; }
    }
    if (!c) {
        if (sm->count >= CONTAINER_MAX)
            return -1;
        c = &sm->containers[sm->count++];
    }

    c_strcpy(c->name, name, CONTAINER_NAME_MAX);
    c->state = CONTAINER_CREATED;
    c->policy = policy;
    c->depends_on = depends_on;
    for (unsigned k = 0; k < RES_KIND_COUNT; ++k) {
        c->limits.max[k] = limits ? limits->max[k] : RES_UNLIMITED;
        c->usage.cur[k] = 0;
    }
    c->start_count = 0;
    c->restart_count = 0;
    cap_space_init(&c->cspace, sm->reg); /* a fresh, empty capability domain */
    return c->id;
}

/* A dependency is satisfied if there is none, or it exists and is RUNNING. */
static int dep_running(struct service_manager *sm, const struct container *c)
{
    if (c->depends_on < 0)
        return 1;
    struct container *d = svc_get(sm, c->depends_on);
    return d && d->state == CONTAINER_RUNNING;
}

enum svc_result svc_start(struct service_manager *sm, int id)
{
    struct container *c = svc_get(sm, id);
    if (!c) return SVC_ERR_NOTFOUND;
    if (c->state != CONTAINER_CREATED && c->state != CONTAINER_STOPPED &&
        c->state != CONTAINER_FAILED)
        return SVC_ERR_STATE;
    if (!dep_running(sm, c))
        return SVC_ERR_DEP;
    c->state = CONTAINER_RUNNING;
    c->start_count++;
    sm->starts++;
    return SVC_OK;
}

enum svc_result svc_stop(struct service_manager *sm, int id)
{
    struct container *c = svc_get(sm, id);
    if (!c) return SVC_ERR_NOTFOUND;
    if (c->state != CONTAINER_RUNNING)
        return SVC_ERR_STATE;
    c->state = CONTAINER_STOPPED;
    sm->stops++;
    return SVC_OK;
}

enum svc_result svc_fail(struct service_manager *sm, int id)
{
    struct container *c = svc_get(sm, id);
    if (!c) return SVC_ERR_NOTFOUND;
    if (c->state != CONTAINER_RUNNING)
        return SVC_ERR_STATE;
    c->state = CONTAINER_FAILED;
    return SVC_OK;
}

enum svc_result svc_destroy(struct service_manager *sm, int id)
{
    struct container *c = svc_get(sm, id);
    if (!c) return SVC_ERR_NOTFOUND;
    /* Release every resource and drop every capability the container held. */
    for (unsigned k = 0; k < RES_KIND_COUNT; ++k)
        c->usage.cur[k] = 0;
    cap_space_init(&c->cspace, sm->reg); /* clears all held capabilities */
    c->name[0] = '\0';
    c->state = CONTAINER_FREE;
    c->policy = RESTART_NEVER;
    c->depends_on = -1;
    return SVC_OK;
}

enum svc_result svc_start_all(struct service_manager *sm)
{
    if (!sm) return SVC_ERR_PARAM;
    /* Repeatedly start any container whose dependency is already running, until
     * no further progress is possible. If anything startable remains, the graph
     * has a missing dependency or a cycle. */
    for (;;) {
        int progressed = 0;
        int pending = 0;
        for (unsigned i = 0; i < sm->count; ++i) {
            struct container *c = &sm->containers[i];
            if (c->state != CONTAINER_CREATED && c->state != CONTAINER_STOPPED)
                continue;
            pending = 1;
            if (dep_running(sm, c)) {
                c->state = CONTAINER_RUNNING;
                c->start_count++;
                sm->starts++;
                progressed = 1;
            }
        }
        if (!pending)
            return SVC_OK;
        if (!progressed)
            return SVC_ERR_DEP; /* nothing left can start: missing dep or cycle */
    }
}

unsigned svc_supervise(struct service_manager *sm)
{
    if (!sm) return 0;
    unsigned restarted = 0;
    for (unsigned i = 0; i < sm->count; ++i) {
        struct container *c = &sm->containers[i];
        int restart = 0;
        if (c->state == CONTAINER_FAILED &&
            (c->policy == RESTART_ON_FAILURE || c->policy == RESTART_ALWAYS))
            restart = 1;
        else if (c->state == CONTAINER_STOPPED && c->policy == RESTART_ALWAYS)
            restart = 1;
        if (restart && dep_running(sm, c)) {
            c->state = CONTAINER_RUNNING;
            c->start_count++;
            c->restart_count++;
            sm->starts++;
            sm->restarts++;
            restarted++;
        }
    }
    return restarted;
}

/* ---- resource controls ---- */

enum svc_result res_charge(struct service_manager *sm, int id, enum res_kind k,
                           uint64_t amount)
{
    struct container *c = svc_get(sm, id);
    if (!c || k >= RES_KIND_COUNT)
        return SVC_ERR_PARAM;
    uint64_t lim = c->limits.max[k];
    uint64_t cur = c->usage.cur[k];
    if (lim != RES_UNLIMITED && (cur >= lim || amount > lim - cur)) {
        sm->quota_denials++;
        return SVC_ERR_QUOTA;
    }
    c->usage.cur[k] = cur + amount;
    return SVC_OK;
}

enum svc_result res_release(struct service_manager *sm, int id, enum res_kind k,
                            uint64_t amount)
{
    struct container *c = svc_get(sm, id);
    if (!c || k >= RES_KIND_COUNT)
        return SVC_ERR_PARAM;
    uint64_t cur = c->usage.cur[k];
    c->usage.cur[k] = amount > cur ? 0 : cur - amount; /* never underflow */
    return SVC_OK;
}

cap_handle container_install_cap(struct service_manager *sm, int id, int oref,
                                 uint32_t rights, uint64_t badge)
{
    struct container *c = svc_get(sm, id);
    if (!c)
        return CAP_NULL;
    if (res_charge(sm, id, RES_CAPS, 1) != SVC_OK)
        return CAP_NULL; /* over the capability quota */
    cap_handle h = cap_install(&c->cspace, oref, rights, badge);
    if (h == CAP_NULL)
        res_release(sm, id, RES_CAPS, 1); /* install failed: refund the charge */
    return h;
}

/* ===================================================================== */
/* Kernel glue: builds a service manager over its own object registry, runs */
/* a boot self-test exercising isolation, quotas, dependency-ordered startup */
/* and supervision, and prints the result. Excluded by CONTAINER_HOST_TEST.  */
/* ===================================================================== */
#ifndef CONTAINER_HOST_TEST

#include "serial.h"

static struct cap_registry    g_svc_reg;
static struct service_manager g_svc;
static int                    g_svc_secret; /* a kernel object only "db" may touch */

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

void container_selftest(void)
{
    cap_registry_init(&g_svc_reg);
    svc_init(&g_svc, &g_svc_reg);

    int ok = 1;

    /* Two containers; "web" depends on "db". web is capped at 2 capabilities and
     * 4096 bytes of memory to exercise quotas; db restarts on failure. */
    struct res_limits db_lim  = { .max = { [RES_THREADS] = 4, [RES_MEMORY] = 1u << 20, [RES_CAPS] = 8 } };
    struct res_limits web_lim = { .max = { [RES_THREADS] = 2, [RES_MEMORY] = 4096, [RES_CAPS] = 2 } };
    int db  = svc_create(&g_svc, "db",  &db_lim,  RESTART_ON_FAILURE, -1);
    int web = svc_create(&g_svc, "web", &web_lim, RESTART_ALWAYS, db);
    if (db < 0 || web < 0) ok = 0;

    /* Dependency-ordered startup: db must reach RUNNING before web. Starting web
     * directly while db is down is refused. */
    if (svc_start(&g_svc, web) != SVC_ERR_DEP) ok = 0;
    if (svc_start_all(&g_svc) != SVC_OK) ok = 0;
    if (svc_running_count(&g_svc) != 2) ok = 0;

    /* Isolation: a capability to g_svc_secret is granted only to db's domain.
     * web was never given it, so web cannot reach the object. */
    int oref = cap_object_create(&g_svc_reg, CAP_OBJ_MEMORY, 0x5EC,
                                 &g_svc_secret, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    cap_handle dbcap = container_install_cap(&g_svc, db, oref, CAP_RIGHT_READ, 0);
    if (dbcap == CAP_NULL) ok = 0;
    enum cap_obj_type ty; void *p;
    if (cap_resolve(&g_svc.containers[db].cspace, dbcap, CAP_RIGHT_READ, &ty, &p) != CAP_OK) ok = 0;
    if (p != &g_svc_secret) ok = 0;
    /* web holds no capability at all -> the same handle value names nothing. */
    if (cap_check(&g_svc.containers[web].cspace, dbcap, CAP_RIGHT_READ) == CAP_OK) ok = 0;

    /* Resource quota: web may hold at most 2 capabilities; the 3rd is denied. */
    container_install_cap(&g_svc, web, oref, CAP_RIGHT_READ, 0);
    container_install_cap(&g_svc, web, oref, CAP_RIGHT_READ, 0);
    if (container_install_cap(&g_svc, web, oref, CAP_RIGHT_READ, 0) != CAP_NULL) ok = 0;
    /* Memory quota: charge up to the limit, then one byte over is denied. */
    if (res_charge(&g_svc, web, RES_MEMORY, 4096) != SVC_OK) ok = 0;
    if (res_charge(&g_svc, web, RES_MEMORY, 1) != SVC_ERR_QUOTA) ok = 0;

    /* Supervision: web crashes; its ALWAYS policy restarts it (db still up). */
    if (svc_fail(&g_svc, web) != SVC_OK) ok = 0;
    if (svc_running_count(&g_svc) != 1) ok = 0;
    unsigned n = svc_supervise(&g_svc);
    if (n != 1) ok = 0;
    if (g_svc.containers[web].restart_count != 1) ok = 0;
    if (svc_running_count(&g_svc) != 2) ok = 0;

    /* Destroy releases resources and drops the domain's capabilities. */
    if (svc_destroy(&g_svc, web) != SVC_OK) ok = 0;
    if (g_svc.containers[web].state != CONTAINER_FREE) ok = 0;
    if (svc_running_count(&g_svc) != 1) ok = 0;

    if (ok) {
        serial_write("[CONTAINER][SELFTEST] PASS: capability-isolated containers, "
                     "dependency-ordered start, quotas enforced, supervised restart (starts=");
        put_dec(g_svc.starts);
        serial_write(", restarts=");
        put_dec(g_svc.restarts);
        serial_write(", quota denials=");
        put_dec(g_svc.quota_denials);
        serial_write(")\r\n");
    } else {
        serial_write("[CONTAINER][SELFTEST] FAIL\r\n");
    }
}

void container_init(void)
{
    serial_write("[CONTAINER] Initializing service manager (capability-isolated containers)\r\n");
    container_selftest();
}

#endif /* CONTAINER_HOST_TEST */
