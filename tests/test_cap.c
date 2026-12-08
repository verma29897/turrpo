/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "cap.h"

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

/* A stand-in object a capability can name; its address is the kernel pointer. */
static int g_obj_a, g_obj_b, g_obj_c;

static void test_install_check_resolve(void)
{
    printf("[test] install / check / resolve and the rights ceiling\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);

    /* Ceiling excludes EXECUTE and MAP on purpose. */
    uint32_t ceiling = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_DERIVE;
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 42, &g_obj_a, ceiling);
    CHECK(oref >= 0, "object registered");
    CHECK(cap_object_count(&reg) == 1, "one live object");

    cap_handle h = cap_install(&cs, oref, CAP_RIGHTS_ALL, 0xF00D);
    CHECK(h != CAP_NULL, "install returns a handle");
    CHECK(cap_space_count(&cs) == 1, "one capability held");

    uint32_t rights = 0;
    CHECK(cap_rights(&cs, h, &rights) == CAP_OK, "query rights");
    CHECK(rights == ceiling, "rights clamped to the object ceiling");
    CHECK(!(rights & CAP_RIGHT_EXECUTE), "EXECUTE never granted (clamped)");

    CHECK(cap_check(&cs, h, CAP_RIGHT_READ) == CAP_OK, "READ allowed");
    CHECK(cap_check(&cs, h, CAP_RIGHT_READ | CAP_RIGHT_WRITE) == CAP_OK, "READ|WRITE allowed");
    CHECK(cap_check(&cs, h, CAP_RIGHT_EXECUTE) == CAP_ERR_RIGHTS, "EXECUTE denied");

    enum cap_obj_type ty = CAP_OBJ_NULL;
    void *p = 0;
    CHECK(cap_resolve(&cs, h, CAP_RIGHT_READ, &ty, &p) == CAP_OK, "resolve with READ");
    CHECK(ty == CAP_OBJ_FILE, "resolved object type");
    CHECK(p == &g_obj_a, "resolved object pointer");
    CHECK(cap_resolve(&cs, h, CAP_RIGHT_EXECUTE, &ty, &p) == CAP_ERR_RIGHTS,
          "resolve blocked without the right");

    uint64_t badge = 0;
    CHECK(cap_badge(&cs, h, &badge) == CAP_OK && badge == 0xF00D, "badge round-trips");
}

static void test_no_ambient_authority(void)
{
    printf("[test] no ambient authority: forged and null handles name nothing\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_DEVICE, 1, &g_obj_a, CAP_RIGHTS_ALL);
    (void)oref;

    /* Nothing installed in this slot layout yet beyond index 0 after we install. */
    CHECK(cap_check(&cs, CAP_NULL, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "null handle invalid");
    CHECK(cap_check(&cs, 0x00000001u, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "empty slot 0 invalid");
    CHECK(cap_check(&cs, 0x00070003u, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "random handle invalid");
    CHECK(cap_check(&cs, 0xffff0001u, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "out-of-range index invalid");

    cap_handle h = cap_install(&cs, oref, CAP_RIGHT_READ, 0);
    CHECK(h != CAP_NULL, "install ok");
    /* Right index, wrong generation -> still invalid (cannot forge a generation). */
    cap_handle forged = (h & 0xffff0000u) | ((h + 7) & 0xffffu);
    CHECK(forged != h, "forged handle differs");
    CHECK(cap_check(&cs, forged, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE,
          "wrong generation cannot be forged");
    CHECK(cap_check(&cs, h, CAP_RIGHT_READ) == CAP_OK, "the real handle still works");
    /* Null output pointers are tolerated by check/resolve. */
    CHECK(cap_resolve(&cs, h, CAP_RIGHT_READ, 0, 0) == CAP_OK, "resolve tolerates null outs");
}

static void test_delete_and_slot_reuse(void)
{
    printf("[test] delete invalidates a handle; reused slots get fresh generations\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_MEMORY, 9, &g_obj_a, CAP_RIGHTS_ALL);

    cap_handle h1 = cap_install(&cs, oref, CAP_RIGHT_READ, 0);
    CHECK(h1 != CAP_NULL, "install h1");
    CHECK(cap_delete(&cs, h1) == CAP_OK, "delete h1");
    CHECK(cap_space_count(&cs) == 0, "slot freed");
    CHECK(cap_check(&cs, h1, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "deleted handle is dead");
    CHECK(cap_delete(&cs, h1) == CAP_ERR_BADHANDLE, "double delete rejected");

    /* Reinstalling reuses the slot but the generation advanced, so the old
     * handle can never be revived. */
    cap_handle h2 = cap_install(&cs, oref, CAP_RIGHT_READ, 0);
    CHECK(h2 != CAP_NULL, "reinstall h2");
    CHECK(h2 != h1, "reused slot yields a different handle");
    CHECK(cap_check(&cs, h2, CAP_RIGHT_READ) == CAP_OK, "h2 works");
    CHECK(cap_check(&cs, h1, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "stale h1 still dead");
}

static void test_isolation_between_domains(void)
{
    printf("[test] domain isolation: a handle is meaningless in another cspace\n");
    struct cap_registry reg;
    struct cap_space a, b;
    cap_registry_init(&reg);
    cap_space_init(&a, &reg);
    cap_space_init(&b, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 1, &g_obj_a, CAP_RIGHTS_ALL);

    cap_handle ha = cap_install(&a, oref, CAP_RIGHT_READ, 0);
    CHECK(ha != CAP_NULL, "install in A");
    CHECK(cap_check(&a, ha, CAP_RIGHT_READ) == CAP_OK, "A can use its own cap");
    /* B holds nothing: the same handle value resolves to an empty slot. */
    CHECK(cap_check(&b, ha, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "B cannot use A's handle");
    CHECK(cap_space_count(&b) == 0, "B holds no capabilities");
}

static void test_derive_attenuation(void)
{
    printf("[test] derive attenuates; amplification and missing DERIVE are rejected\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 1, &g_obj_a,
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_DERIVE);
    cap_handle parent = cap_install(&cs, oref, CAP_RIGHTS_ALL, 0);

    /* Subset derive succeeds. */
    cap_handle child;
    CHECK(cap_derive(&cs, parent, CAP_RIGHT_READ, &child) == CAP_OK, "derive read-only child");
    CHECK(cap_check(&cs, child, CAP_RIGHT_READ) == CAP_OK, "child can read");
    CHECK(cap_check(&cs, child, CAP_RIGHT_WRITE) == CAP_ERR_RIGHTS, "child cannot write");

    /* The read-only child lacks DERIVE, so it cannot mint anything. */
    cap_handle gchild;
    CHECK(cap_derive(&cs, child, CAP_RIGHT_READ, &gchild) == CAP_ERR_RIGHTS,
          "child without DERIVE cannot derive");

    /* A child that keeps DERIVE but not WRITE cannot amplify to WRITE. */
    cap_handle rdchild;
    CHECK(cap_derive(&cs, parent, CAP_RIGHT_READ | CAP_RIGHT_DERIVE, &rdchild) == CAP_OK,
          "derive read+derive child");
    cap_handle amp;
    CHECK(cap_derive(&cs, rdchild, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_DERIVE, &amp)
          == CAP_ERR_AMPLIFY, "cannot amplify to WRITE");
    /* But a further subset is fine. */
    CHECK(cap_derive(&cs, rdchild, CAP_RIGHT_READ, &amp) == CAP_OK, "further attenuation ok");
    /* Empty-rights derive is a valid (useless) attenuation. */
    cap_handle empty;
    CHECK(cap_derive(&cs, parent, 0, &empty) == CAP_OK, "empty-rights derive ok");
    CHECK(cap_check(&cs, empty, CAP_RIGHT_READ) == CAP_ERR_RIGHTS, "empty cap grants nothing");

    CHECK(cap_derive(&cs, parent, CAP_RIGHT_READ, 0) == CAP_ERR_PARAM, "null out rejected");
}

static void test_delegate(void)
{
    printf("[test] delegate requires GRANT, attenuates, and crosses domains only\n");
    struct cap_registry reg;
    struct cap_space server, client, other_reg_space;
    struct cap_registry reg2;
    cap_registry_init(&reg);
    cap_registry_init(&reg2);
    cap_space_init(&server, &reg);
    cap_space_init(&client, &reg);
    cap_space_init(&other_reg_space, &reg2);

    int oref = cap_object_create(&reg, CAP_OBJ_ENDPOINT, 1, &g_obj_a,
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    cap_handle scap = cap_install(&server, oref, CAP_RIGHTS_ALL, 0xAA);

    /* Delegate read-only into the client. */
    cap_handle ccap;
    CHECK(cap_delegate(&server, scap, &client, CAP_RIGHT_READ, &ccap) == CAP_OK, "delegate ok");
    CHECK(cap_check(&client, ccap, CAP_RIGHT_READ) == CAP_OK, "client can read");
    CHECK(cap_check(&client, ccap, CAP_RIGHT_WRITE) == CAP_ERR_RIGHTS, "client cannot write");
    uint64_t b = 0;
    CHECK(cap_badge(&client, ccap, &b) == CAP_OK && b == 0xAA, "badge carried on delegate");

    /* The client's delegated cap is read-only (no GRANT), so the client cannot
     * redelegate it onward -- note the lookup is always against the holder's own
     * cspace, so this must pass (&client, ccap), the pair that names it. */
    cap_handle bad;
    CHECK(cap_delegate(&client, ccap, &server, CAP_RIGHT_READ, &bad) == CAP_ERR_RIGHTS,
          "client's read-only cap lacks GRANT to redelegate");

    /* A cap stripped of GRANT cannot delegate even a subset. */
    cap_handle nogrant;
    CHECK(cap_derive(&server, scap, CAP_RIGHT_READ, &nogrant) == CAP_ERR_RIGHTS,
          "object had no DERIVE, so no in-place children");
    /* (scap can still delegate because it holds GRANT.) */
    cap_handle amp;
    CHECK(cap_delegate(&server, scap, &client, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT,
                       &amp) == CAP_OK, "delegate a subset-with-grant ok");

    /* Cross-registry delegation is rejected: capabilities are registry-relative. */
    cap_handle xcap;
    CHECK(cap_delegate(&server, scap, &other_reg_space, CAP_RIGHT_READ, &xcap) == CAP_ERR_PARAM,
          "cannot delegate across object registries");
}

static void test_revocation_cascade(void)
{
    printf("[test] revocation kills every capability to an object, everywhere\n");
    struct cap_registry reg;
    struct cap_space a, b;
    cap_registry_init(&reg);
    cap_space_init(&a, &reg);
    cap_space_init(&b, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 7, &g_obj_a,
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT |
                                 CAP_RIGHT_DERIVE | CAP_RIGHT_REVOKE);
    cap_handle root = cap_install(&a, oref, CAP_RIGHTS_ALL, 0);
    cap_handle child;
    CHECK(cap_derive(&a, root, CAP_RIGHT_READ | CAP_RIGHT_DERIVE, &child) == CAP_OK, "derive child");
    cap_handle deleg;
    CHECK(cap_delegate(&a, root, &b, CAP_RIGHT_READ, &deleg) == CAP_OK, "delegate to B");

    /* All three live before revocation. */
    CHECK(cap_check(&a, root, CAP_RIGHT_READ) == CAP_OK, "root live");
    CHECK(cap_check(&a, child, CAP_RIGHT_READ) == CAP_OK, "child live");
    CHECK(cap_check(&b, deleg, CAP_RIGHT_READ) == CAP_OK, "delegated live");

    /* A capability without REVOKE cannot revoke. */
    CHECK(cap_revoke(&b, deleg) == CAP_ERR_RIGHTS, "delegated read-only cap cannot revoke");

    /* Revoke through the root (which holds REVOKE). */
    CHECK(cap_revoke(&a, root) == CAP_OK, "revoke via root");
    CHECK(cap_check(&a, root, CAP_RIGHT_READ) == CAP_ERR_REVOKED, "root now revoked");
    CHECK(cap_check(&a, child, CAP_RIGHT_READ) == CAP_ERR_REVOKED, "child now revoked");
    CHECK(cap_check(&b, deleg, CAP_RIGHT_READ) == CAP_ERR_REVOKED, "delegated now revoked");
    CHECK(cap_rights(&a, root, 0) == CAP_ERR_REVOKED, "rights query on revoked cap");
    CHECK(cap_resolve(&a, root, CAP_RIGHT_READ, 0, 0) == CAP_ERR_REVOKED, "resolve on revoked cap");

    /* A revoked capability can still be deleted to reclaim its slot. */
    CHECK(cap_delete(&a, root) == CAP_OK, "revoked cap can be deleted");
    CHECK(cap_check(&a, root, CAP_RIGHT_READ) == CAP_ERR_BADHANDLE, "deleted after revoke");
}

static void test_destroy_and_aba(void)
{
    printf("[test] destroy frees the object; reuse does not revive old capabilities\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 1, &g_obj_a, CAP_RIGHTS_ALL);
    cap_handle h = cap_install(&cs, oref, CAP_RIGHT_READ, 0);
    CHECK(cap_check(&cs, h, CAP_RIGHT_READ) == CAP_OK, "cap live");

    CHECK(cap_object_destroy(&reg, oref) == CAP_OK, "destroy object");
    CHECK(cap_object_count(&reg) == 0, "no live objects");
    CHECK(cap_check(&cs, h, CAP_RIGHT_READ) == CAP_ERR_REVOKED, "cap dead after destroy");

    /* Reuse the freed registry slot for a different object; the stale handle
     * must not spring back to life (no ABA). */
    int oref2 = cap_object_create(&reg, CAP_OBJ_DEVICE, 2, &g_obj_b, CAP_RIGHTS_ALL);
    CHECK(oref2 == oref, "freed registry slot reused");
    CHECK(cap_check(&cs, h, CAP_RIGHT_READ) == CAP_ERR_REVOKED, "old handle stays dead across reuse");

    cap_handle h2 = cap_install(&cs, oref2, CAP_RIGHT_READ, 0);
    enum cap_obj_type ty; void *p;
    CHECK(cap_resolve(&cs, h2, CAP_RIGHT_READ, &ty, &p) == CAP_OK, "new cap resolves");
    CHECK(ty == CAP_OBJ_DEVICE && p == &g_obj_b, "new cap names the new object");
}

static void test_exhaustion(void)
{
    printf("[test] capability-space and registry exhaustion are reported\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);
    int oref = cap_object_create(&reg, CAP_OBJ_FILE, 1, &g_obj_a, CAP_RIGHTS_ALL);

    unsigned installed = 0;
    for (unsigned i = 0; i < CAP_SPACE_SLOTS + 4; ++i) {
        cap_handle h = cap_install(&cs, oref, CAP_RIGHT_READ, 0);
        if (h != CAP_NULL) installed++;
    }
    CHECK(installed == CAP_SPACE_SLOTS, "install stops at the slot limit");
    CHECK(cap_space_count(&cs) == CAP_SPACE_SLOTS, "space full");

    /* Fill the object registry too. */
    unsigned objs = 1;
    for (unsigned i = 0; i < CAP_MAX_OBJECTS + 4; ++i) {
        int r = cap_object_create(&reg, CAP_OBJ_FILE, i, &g_obj_c, CAP_RIGHTS_ALL);
        if (r >= 0) objs++;
    }
    CHECK(objs == CAP_MAX_OBJECTS, "object registry stops at its limit");

    /* Bad object refs are rejected by install. */
    CHECK(cap_install(&cs, -1, CAP_RIGHT_READ, 0) == CAP_NULL, "negative oref rejected");
    CHECK(cap_install(&cs, 9999, CAP_RIGHT_READ, 0) == CAP_NULL, "huge oref rejected");
}

static void test_param_guards(void)
{
    printf("[test] null-argument guards\n");
    struct cap_registry reg;
    struct cap_space cs;
    cap_registry_init(&reg);
    cap_space_init(&cs, &reg);

    CHECK(cap_check(0, 1, CAP_RIGHT_READ) == CAP_ERR_PARAM, "null cspace -> PARAM");
    CHECK(cap_object_create(0, CAP_OBJ_FILE, 0, 0, 0) == -1, "null registry -> -1");
    CHECK(cap_object_create(&reg, CAP_OBJ_NULL, 0, 0, 0) == -1, "NULL type rejected");
    CHECK(cap_object_revoke(&reg, 0) == CAP_ERR_PARAM, "revoke unknown object -> PARAM");
    CHECK(cap_object_destroy(&reg, -1) == CAP_ERR_PARAM, "destroy bad ref -> PARAM");
    CHECK(cap_install(0, 0, 0, 0) == CAP_NULL, "install null cspace -> CAP_NULL");

    const char *s = cap_strerror(CAP_ERR_AMPLIFY);
    CHECK(s != 0 && s[0] != '\0', "strerror returns text");
}

int main(void)
{
    test_install_check_resolve();
    test_no_ambient_authority();
    test_delete_and_slot_reuse();
    test_isolation_between_domains();
    test_derive_attenuation();
    test_delegate();
    test_revocation_cascade();
    test_destroy_and_aba();
    test_exhaustion();
    test_param_guards();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
