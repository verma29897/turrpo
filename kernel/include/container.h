/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_CONTAINER_H
#define TURRPO_CONTAINER_H

#include <stdint.h>
#include "cap.h"

#define CONTAINER_MAX      8u
#define CONTAINER_NAME_MAX 16u

#define RES_UNLIMITED ((uint64_t)~0ull)

enum container_state {
    CONTAINER_FREE = 0,  /* unused manager slot */
    CONTAINER_CREATED,   /* created, never started */
    CONTAINER_RUNNING,
    CONTAINER_STOPPED,   /* cleanly stopped */
    CONTAINER_FAILED     /* crashed; supervision decides what happens next */
};

enum restart_policy {
    RESTART_NEVER = 0,   /* never auto-restart */
    RESTART_ON_FAILURE,  /* restart only after a failure */
    RESTART_ALWAYS       /* restart after a failure or a clean stop */
};

enum res_kind {
    RES_THREADS = 0,
    RES_MEMORY,          /* bytes */
    RES_CAPS,            /* held capabilities */
    RES_KIND_COUNT
};

enum svc_result {
    SVC_OK = 0,
    SVC_ERR_PARAM,
    SVC_ERR_NOSPACE,   /* the manager is full */
    SVC_ERR_EXISTS,    /* a container with that name exists */
    SVC_ERR_NOTFOUND,
    SVC_ERR_STATE,     /* illegal lifecycle transition */
    SVC_ERR_DEP,       /* a dependency is not running, missing, or cyclic */
    SVC_ERR_QUOTA      /* a resource limit would be exceeded */
};

struct res_limits { uint64_t max[RES_KIND_COUNT]; }; /* per kind; RES_UNLIMITED = no cap */
struct res_usage  { uint64_t cur[RES_KIND_COUNT]; };

struct container {
    char                 name[CONTAINER_NAME_MAX];
    int                  id;
    enum container_state state;
    enum restart_policy  policy;
    int                  depends_on;    /* container id that must run first, or -1 */
    struct cap_space     cspace;        /* the container's own capability domain */
    struct res_limits    limits;
    struct res_usage     usage;
    unsigned             start_count;   /* total starts (incl. restarts) */
    unsigned             restart_count; /* supervised restarts */
};

struct service_manager {
    struct cap_registry *reg;                      /* registry shared by all containers */
    struct container     containers[CONTAINER_MAX];
    unsigned             count;                    /* high-water mark of slots used */
    unsigned             starts;                   /* aggregate lifecycle stats */
    unsigned             stops;
    unsigned             restarts;
    unsigned             quota_denials;
};

const char *svc_strerror(enum svc_result r);

void svc_init(struct service_manager *sm, struct cap_registry *reg);

/* Create a container. `limits` may be NULL for all-unlimited. `depends_on` is a
 * container id (which must already exist) or -1. Returns the new id, or -1. */
int svc_create(struct service_manager *sm, const char *name,
               const struct res_limits *limits, enum restart_policy policy,
               int depends_on);

struct container *svc_get(struct service_manager *sm, int id);   /* NULL if absent */
struct container *svc_find(struct service_manager *sm, const char *name);
unsigned          svc_running_count(const struct service_manager *sm);

/* Lifecycle. start requires the container's dependency (if any) to be RUNNING. */
enum svc_result svc_start(struct service_manager *sm, int id);
enum svc_result svc_stop(struct service_manager *sm, int id);
enum svc_result svc_fail(struct service_manager *sm, int id);    /* mark crashed */
enum svc_result svc_destroy(struct service_manager *sm, int id); /* release + free slot */

/* Start every CREATED/STOPPED container in dependency order. Returns SVC_OK, or
 * SVC_ERR_DEP if the graph cannot be satisfied (missing dependency or a cycle). */
enum svc_result svc_start_all(struct service_manager *sm);

/* Apply each FAILED/STOPPED container's restart policy. Returns how many were
 * restarted. (FAILED -> restart under ON_FAILURE or ALWAYS; STOPPED -> restart
 * under ALWAYS only; NEVER never restarts.) */
unsigned svc_supervise(struct service_manager *sm);

/* Resource controls: charge/release against a container's quota. A charge that
 * would exceed the limit is denied (and counted in quota_denials). */
enum svc_result res_charge(struct service_manager *sm, int id, enum res_kind k, uint64_t amount);
enum svc_result res_release(struct service_manager *sm, int id, enum res_kind k, uint64_t amount);

/* Install a capability into a container's own domain, charged against its
 * RES_CAPS quota (a container cannot hold more capabilities than its limit).
 * Returns CAP_NULL on quota denial or a full capability space. */
cap_handle container_install_cap(struct service_manager *sm, int id, int oref,
                                 uint32_t rights, uint64_t badge);

/* ---- kernel glue (excluded from the host build by CONTAINER_HOST_TEST) ---- */
void container_init(void);
void container_selftest(void);

#endif /* TURRPO_CONTAINER_H */
