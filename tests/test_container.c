/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "container.h"

#include <stdio.h>
#include <stdint.h>

static int g_checks;
static int g_failures;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("  FAIL (line %d): %s\n", __LINE__, (msg));             \
        }                                                                  \
    } while (0)

static int g_obj_a, g_obj_b;

static struct res_limits limits3(uint64_t th, uint64_t mem, uint64_t caps)
{
    struct res_limits l;
    l.max[RES_THREADS] = th;
    l.max[RES_MEMORY] = mem;
    l.max[RES_CAPS] = caps;
    return l;
}

static void test_create_and_lookup(void)
{
    printf("[test] create / find / get, name uniqueness, exhaustion\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);

    int a = svc_create(&sm, "alpha", 0, RESTART_NEVER, -1);
    CHECK(a >= 0, "create alpha");
    CHECK(svc_find(&sm, "alpha") == svc_get(&sm, a), "find matches get");
    CHECK(svc_get(&sm, a)->state == CONTAINER_CREATED, "starts in CREATED");
    CHECK(svc_create(&sm, "alpha", 0, RESTART_NEVER, -1) == -1, "duplicate name rejected");
    CHECK(svc_create(&sm, "", 0, RESTART_NEVER, -1) == -1, "empty name rejected");
    CHECK(svc_create(&sm, "beta", 0, RESTART_NEVER, 999) == -1, "missing dependency rejected");
    CHECK(svc_get(&sm, 999) == 0, "bad id -> null");
    CHECK(svc_get(&sm, -1) == 0, "negative id -> null");

    /* Fill the manager to its limit. */
    unsigned made = 1;
    char nm[8];
    for (unsigned i = 0; i < CONTAINER_MAX + 3; ++i) {
        nm[0] = 'c'; nm[1] = (char)('0' + (i % 10)); nm[2] = (char)('a' + i); nm[3] = '\0';
        if (svc_create(&sm, nm, 0, RESTART_NEVER, -1) >= 0) made++;
    }
    CHECK(made == CONTAINER_MAX, "create stops at CONTAINER_MAX");
}

static void test_lifecycle_transitions(void)
{
    printf("[test] lifecycle state machine and illegal transitions\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);
    int id = svc_create(&sm, "svc", 0, RESTART_NEVER, -1);

    CHECK(svc_stop(&sm, id) == SVC_ERR_STATE, "cannot stop a CREATED container");
    CHECK(svc_fail(&sm, id) == SVC_ERR_STATE, "cannot fail a CREATED container");
    CHECK(svc_start(&sm, id) == SVC_OK, "start CREATED -> RUNNING");
    CHECK(svc_get(&sm, id)->state == CONTAINER_RUNNING, "now RUNNING");
    CHECK(svc_get(&sm, id)->start_count == 1, "start counted");
    CHECK(svc_start(&sm, id) == SVC_ERR_STATE, "cannot start a RUNNING container");
    CHECK(svc_stop(&sm, id) == SVC_OK, "stop RUNNING -> STOPPED");
    CHECK(svc_start(&sm, id) == SVC_OK, "restart STOPPED -> RUNNING");
    CHECK(svc_fail(&sm, id) == SVC_OK, "fail RUNNING -> FAILED");
    CHECK(svc_get(&sm, id)->state == CONTAINER_FAILED, "now FAILED");
    CHECK(svc_start(&sm, id) == SVC_OK, "start FAILED -> RUNNING (manual recovery)");
    CHECK(svc_start(&sm, 123) == SVC_ERR_NOTFOUND, "start unknown -> NOTFOUND");
    CHECK(sm.starts == 3, "aggregate start count");
    CHECK(sm.stops == 1, "aggregate stop count");
}

static void test_dependency_ordering(void)
{
    printf("[test] dependency-ordered startup and cycle detection\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);

    int db    = svc_create(&sm, "db",    0, RESTART_NEVER, -1);
    int cache = svc_create(&sm, "cache", 0, RESTART_NEVER, db);
    int app   = svc_create(&sm, "app",   0, RESTART_NEVER, cache);

    /* Starting app before its chain is up is refused. */
    CHECK(svc_start(&sm, app) == SVC_ERR_DEP, "app blocked until cache runs");
    CHECK(svc_start(&sm, cache) == SVC_ERR_DEP, "cache blocked until db runs");

    CHECK(svc_start_all(&sm) == SVC_OK, "start_all resolves the chain");
    CHECK(svc_get(&sm, db)->state == CONTAINER_RUNNING, "db up");
    CHECK(svc_get(&sm, cache)->state == CONTAINER_RUNNING, "cache up");
    CHECK(svc_get(&sm, app)->state == CONTAINER_RUNNING, "app up");
    CHECK(svc_running_count(&sm) == 3, "all three running");

    /* A dependency cycle cannot be satisfied. */
    struct service_manager sm2;
    svc_init(&sm2, &reg);
    int x = svc_create(&sm2, "x", 0, RESTART_NEVER, -1);
    int y = svc_create(&sm2, "y", 0, RESTART_NEVER, x);
    /* Make x depend on y after the fact -> a cycle. */
    svc_get(&sm2, x)->depends_on = y;
    CHECK(svc_start_all(&sm2) == SVC_ERR_DEP, "cycle detected (no progress possible)");
    CHECK(svc_running_count(&sm2) == 0, "nothing started under a cycle");
}

static void test_resource_quotas(void)
{
    printf("[test] resource charge / release / deny and unlimited kinds\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);
    struct res_limits lim = limits3(4, 4096, RES_UNLIMITED);
    int id = svc_create(&sm, "svc", &lim, RESTART_NEVER, -1);

    CHECK(res_charge(&sm, id, RES_MEMORY, 4000) == SVC_OK, "charge within limit");
    CHECK(res_charge(&sm, id, RES_MEMORY, 96) == SVC_OK, "charge up to the limit");
    CHECK(res_charge(&sm, id, RES_MEMORY, 1) == SVC_ERR_QUOTA, "one byte over is denied");
    CHECK(sm.quota_denials == 1, "denial counted");
    CHECK(svc_get(&sm, id)->usage.cur[RES_MEMORY] == 4096, "usage unchanged by denial");

    CHECK(res_release(&sm, id, RES_MEMORY, 4096) == SVC_OK, "release");
    CHECK(svc_get(&sm, id)->usage.cur[RES_MEMORY] == 0, "usage back to zero");
    CHECK(res_release(&sm, id, RES_MEMORY, 999) == SVC_OK, "over-release clamps, no underflow");
    CHECK(svc_get(&sm, id)->usage.cur[RES_MEMORY] == 0, "stays at zero");

    CHECK(res_charge(&sm, id, RES_THREADS, 4) == SVC_OK, "threads to limit");
    CHECK(res_charge(&sm, id, RES_THREADS, 1) == SVC_ERR_QUOTA, "threads over limit denied");

    /* RES_CAPS was unlimited: a large charge still succeeds. */
    CHECK(res_charge(&sm, id, RES_CAPS, 1000000) == SVC_OK, "unlimited kind never denies");
    CHECK(res_charge(&sm, id, RES_MEMORY, 0) == SVC_OK, "zero charge always ok");
    CHECK(res_charge(&sm, 77, RES_MEMORY, 1) == SVC_ERR_PARAM, "charge unknown id -> PARAM");
}

static void test_isolation_and_cap_quota(void)
{
    printf("[test] capability isolation between containers + RES_CAPS quota\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);
    struct res_limits tight = limits3(RES_UNLIMITED, RES_UNLIMITED, 2);
    int a = svc_create(&sm, "a", &tight, RESTART_NEVER, -1);
    int b = svc_create(&sm, "b", &tight, RESTART_NEVER, -1);

    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 1, &g_obj_a,
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    cap_handle ha = container_install_cap(&sm, a, oref, CAP_RIGHT_READ, 0);
    CHECK(ha != CAP_NULL, "a gets a capability");
    CHECK(svc_get(&sm, a)->usage.cur[RES_CAPS] == 1, "cap charged to a's quota");

    enum cap_obj_type ty; void *p;
    CHECK(cap_resolve(&svc_get(&sm, a)->cspace, ha, CAP_RIGHT_READ, &ty, &p) == CAP_OK,
          "a can use its capability");
    CHECK(p == &g_obj_a, "resolves to the object");
    /* b was never granted anything: the same handle names nothing in b. */
    CHECK(cap_check(&svc_get(&sm, b)->cspace, ha, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE,
          "b cannot use a's capability (isolation)");
    CHECK(svc_get(&sm, b)->usage.cur[RES_CAPS] == 0, "b holds nothing");

    /* a's cap quota is 2: a third install is denied and not charged. */
    int oref2 = cap_object_create(&reg, CAP_OBJ_FILE, 2, &g_obj_b, CAP_RIGHT_READ);
    CHECK(container_install_cap(&sm, a, oref2, CAP_RIGHT_READ, 0) != CAP_NULL, "2nd cap ok");
    CHECK(container_install_cap(&sm, a, oref2, CAP_RIGHT_READ, 0) == CAP_NULL, "3rd cap denied by quota");
    CHECK(svc_get(&sm, a)->usage.cur[RES_CAPS] == 2, "quota not overcharged on denial");
}

static void test_supervision_policies(void)
{
    printf("[test] supervised restart by policy\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);
    int never = svc_create(&sm, "never", 0, RESTART_NEVER, -1);
    int onfail = svc_create(&sm, "onfail", 0, RESTART_ON_FAILURE, -1);
    int always = svc_create(&sm, "always", 0, RESTART_ALWAYS, -1);
    svc_start(&sm, never); svc_start(&sm, onfail); svc_start(&sm, always);

    /* All three crash. */
    svc_fail(&sm, never); svc_fail(&sm, onfail); svc_fail(&sm, always);
    unsigned n = svc_supervise(&sm);
    CHECK(n == 2, "onfail and always restarted, never not");
    CHECK(svc_get(&sm, never)->state == CONTAINER_FAILED, "never stays FAILED");
    CHECK(svc_get(&sm, onfail)->state == CONTAINER_RUNNING, "onfail restarted");
    CHECK(svc_get(&sm, always)->state == CONTAINER_RUNNING, "always restarted");
    CHECK(svc_get(&sm, always)->restart_count == 1, "restart counted");

    /* A clean stop: only ALWAYS is brought back. */
    svc_stop(&sm, onfail);
    svc_stop(&sm, always);
    n = svc_supervise(&sm);
    CHECK(n == 1, "only ALWAYS restarts after a clean stop");
    CHECK(svc_get(&sm, onfail)->state == CONTAINER_STOPPED, "onfail stays stopped");
    CHECK(svc_get(&sm, always)->state == CONTAINER_RUNNING, "always back up");
    CHECK(sm.restarts == 3, "aggregate restart count");
}

static void test_supervision_respects_dependency(void)
{
    printf("[test] supervision does not restart a service whose dependency is down\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);
    /* db does not auto-restart, so it stays down across the supervision pass and
     * we can observe that web is held back while its dependency is unavailable. */
    int db  = svc_create(&sm, "db",  0, RESTART_NEVER,  -1);
    int web = svc_create(&sm, "web", 0, RESTART_ALWAYS, db);
    svc_start_all(&sm);

    svc_fail(&sm, db);
    svc_fail(&sm, web);
    unsigned n = svc_supervise(&sm);
    CHECK(n == 0, "nothing restarted: web's dependency (db) is down");
    CHECK(svc_get(&sm, db)->state == CONTAINER_FAILED, "db stays FAILED (NEVER policy)");
    CHECK(svc_get(&sm, web)->state == CONTAINER_FAILED, "web held back while db is down");

    /* Recover db manually; now supervision can bring web back. */
    CHECK(svc_start(&sm, db) == SVC_OK, "manually recover db");
    unsigned n2 = svc_supervise(&sm);
    CHECK(n2 == 1, "web restarts once db is running");
    CHECK(svc_get(&sm, web)->state == CONTAINER_RUNNING, "web now running");
}

static void test_destroy(void)
{
    printf("[test] destroy releases resources and frees the slot for reuse\n");
    struct cap_registry reg;
    struct service_manager sm;
    cap_registry_init(&reg);
    svc_init(&sm, &reg);
    struct res_limits lim = limits3(RES_UNLIMITED, RES_UNLIMITED, 4);
    int id = svc_create(&sm, "tmp", &lim, RESTART_NEVER, -1);
    svc_start(&sm, id);
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 1, &g_obj_a, CAP_RIGHT_READ);
    container_install_cap(&sm, id, oref, CAP_RIGHT_READ, 0);
    res_charge(&sm, id, RES_MEMORY, 1234);
    CHECK(svc_get(&sm, id)->usage.cur[RES_CAPS] == 1, "held a cap");

    CHECK(svc_destroy(&sm, id) == SVC_OK, "destroy");
    CHECK(svc_get(&sm, id) == 0, "destroyed slot not gettable");
    CHECK(sm.containers[id].state == CONTAINER_FREE, "slot is FREE");
    CHECK(sm.containers[id].usage.cur[RES_MEMORY] == 0, "memory released");
    CHECK(cap_space_count(&sm.containers[id].cspace) == 0, "capabilities dropped");

    /* The freed slot is reused by the next create. */
    int id2 = svc_create(&sm, "next", 0, RESTART_NEVER, -1);
    CHECK(id2 == id, "freed slot reused");
    CHECK(svc_destroy(&sm, 55) == SVC_ERR_NOTFOUND, "destroy unknown -> NOTFOUND");
}

int main(void)
{
    test_create_and_lookup();
    test_lifecycle_transitions();
    test_dependency_ordering();
    test_resource_quotas();
    test_isolation_and_cap_quota();
    test_supervision_policies();
    test_supervision_respects_dependency();
    test_destroy();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
