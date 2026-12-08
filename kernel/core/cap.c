/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "cap.h"

const char *cap_strerror(enum cap_result r)
{
    switch (r) {
    case CAP_OK:            return "ok";
    case CAP_ERR_PARAM:     return "invalid parameter";
    case CAP_ERR_NOSPACE:   return "no free slot";
    case CAP_ERR_BADHANDLE: return "bad or stale handle";
    case CAP_ERR_REVOKED:   return "capability revoked";
    case CAP_ERR_RIGHTS:    return "insufficient rights";
    case CAP_ERR_AMPLIFY:   return "rights amplification rejected";
    }
    return "unknown";
}

/* ---- object registry ---- */

void cap_registry_init(struct cap_registry *reg)
{
    if (!reg) return;
    for (unsigned i = 0; i < CAP_MAX_OBJECTS; ++i) {
        reg->objs[i].type = CAP_OBJ_NULL;
        reg->objs[i].generation = 0;
        reg->objs[i].max_rights = 0;
        reg->objs[i].id = 0;
        reg->objs[i].ptr = 0;
    }
    reg->count = 0;
}

/* Resolve an object ref to its registry entry, or NULL if out of range. A
 * destroyed entry (type CAP_OBJ_NULL) is still returned; callers test the type. */
static struct cap_object *reg_obj(struct cap_registry *reg, int oref)
{
    if (!reg || oref < 0 || (unsigned)oref >= reg->count)
        return 0;
    return &reg->objs[oref];
}

/* Advance a generation, skipping zero so a live object never has generation 0. */
static void gen_bump(struct cap_object *o)
{
    o->generation++;
    if (o->generation == 0)
        o->generation = 1;
}

int cap_object_create(struct cap_registry *reg, enum cap_obj_type type,
                      uint64_t id, void *ptr, uint32_t max_rights)
{
    if (!reg || type == CAP_OBJ_NULL)
        return -1;

    /* Reuse a destroyed slot first; its generation keeps climbing so no stale
     * capability from the previous incarnation can ever match it again. */
    for (unsigned i = 0; i < reg->count; ++i) {
        struct cap_object *o = &reg->objs[i];
        if (o->type == CAP_OBJ_NULL) {
            o->type = (uint16_t)type;
            gen_bump(o);
            o->max_rights = max_rights;
            o->id = id;
            o->ptr = ptr;
            return (int)i;
        }
    }

    if (reg->count >= CAP_MAX_OBJECTS)
        return -1;

    struct cap_object *o = &reg->objs[reg->count];
    o->type = (uint16_t)type;
    o->generation = 1;
    o->max_rights = max_rights;
    o->id = id;
    o->ptr = ptr;
    return (int)reg->count++;
}

enum cap_result cap_object_revoke(struct cap_registry *reg, int oref)
{
    struct cap_object *o = reg_obj(reg, oref);
    if (!o || o->type == CAP_OBJ_NULL)
        return CAP_ERR_PARAM;
    gen_bump(o);
    return CAP_OK;
}

enum cap_result cap_object_destroy(struct cap_registry *reg, int oref)
{
    struct cap_object *o = reg_obj(reg, oref);
    if (!o || o->type == CAP_OBJ_NULL)
        return CAP_ERR_PARAM;
    gen_bump(o);            /* kill outstanding caps first */
    o->type = CAP_OBJ_NULL; /* free the slot (generation preserved for reuse) */
    o->ptr = 0;
    o->max_rights = 0;
    return CAP_OK;
}

unsigned cap_object_count(const struct cap_registry *reg)
{
    if (!reg) return 0;
    unsigned n = 0;
    for (unsigned i = 0; i < reg->count; ++i)
        if (reg->objs[i].type != CAP_OBJ_NULL)
            n++;
    return n;
}

/* ---- capability space ---- */

void cap_space_init(struct cap_space *cs, struct cap_registry *reg)
{
    if (!cs) return;
    cs->reg = reg;
    for (unsigned i = 0; i < CAP_SPACE_SLOTS; ++i) {
        cs->slots[i].obj_type = CAP_OBJ_NULL;
        cs->slots[i].slot_gen = 1; /* never zero: keeps the all-zero handle invalid */
        cs->slots[i].rights = 0;
        cs->slots[i].oref = -1;
        cs->slots[i].obj_gen = 0;
        cs->slots[i].badge = 0;
    }
    cs->in_use = 0;
}

unsigned cap_space_count(const struct cap_space *cs)
{
    return cs ? cs->in_use : 0;
}

static cap_handle slot_handle(unsigned idx, const struct cap_slot *s)
{
    return ((cap_handle)idx << 16) | (cap_handle)s->slot_gen;
}

/* Decode a handle to its slot WITHOUT checking object liveness: validates the
 * index, that the slot is occupied, and that the per-slot generation matches
 * (which is what makes handles unforgeable and detects stale/deleted handles). */
static enum cap_result decode_slot(struct cap_space *cs, cap_handle h,
                                   struct cap_slot **out)
{
    if (!cs)
        return CAP_ERR_PARAM;
    if (h == CAP_NULL)
        return CAP_ERR_BADHANDLE;
    unsigned idx = (unsigned)(h >> 16);
    uint16_t gen = (uint16_t)(h & 0xffffu);
    if (idx >= CAP_SPACE_SLOTS)
        return CAP_ERR_BADHANDLE;
    struct cap_slot *s = &cs->slots[idx];
    if (s->obj_type == CAP_OBJ_NULL)
        return CAP_ERR_BADHANDLE;
    if (s->slot_gen != gen)
        return CAP_ERR_BADHANDLE;
    *out = s;
    return CAP_OK;
}

/* decode_slot plus the object-liveness/revocation check: a capability whose
 * object was revoked or destroyed resolves to CAP_ERR_REVOKED. */
static enum cap_result cap_lookup(struct cap_space *cs, cap_handle h,
                                  struct cap_slot **out)
{
    struct cap_slot *s;
    enum cap_result r = decode_slot(cs, h, &s);
    if (r != CAP_OK)
        return r;
    struct cap_object *o = reg_obj(cs->reg, s->oref);
    if (!o || o->type == CAP_OBJ_NULL || o->generation != s->obj_gen)
        return CAP_ERR_REVOKED;
    *out = s;
    return CAP_OK;
}

cap_handle cap_install(struct cap_space *cs, int oref, uint32_t rights, uint64_t badge)
{
    if (!cs)
        return CAP_NULL;
    struct cap_object *o = reg_obj(cs->reg, oref);
    if (!o || o->type == CAP_OBJ_NULL)
        return CAP_NULL;

    for (unsigned i = 0; i < CAP_SPACE_SLOTS; ++i) {
        struct cap_slot *s = &cs->slots[i];
        if (s->obj_type != CAP_OBJ_NULL)
            continue;
        s->obj_type = o->type;
        if (s->slot_gen == 0)
            s->slot_gen = 1;
        s->rights  = rights & o->max_rights; /* clamp to the object's ceiling */
        s->oref    = oref;
        s->obj_gen = o->generation;
        s->badge   = badge;
        cs->in_use++;
        return slot_handle(i, s);
    }
    return CAP_NULL; /* capability space full */
}

enum cap_result cap_check(struct cap_space *cs, cap_handle h, uint32_t required)
{
    struct cap_slot *s;
    enum cap_result r = cap_lookup(cs, h, &s);
    if (r != CAP_OK)
        return r;
    if ((s->rights & required) != required)
        return CAP_ERR_RIGHTS;
    return CAP_OK;
}

enum cap_result cap_resolve(struct cap_space *cs, cap_handle h, uint32_t required,
                            enum cap_obj_type *out_type, void **out_ptr)
{
    struct cap_slot *s;
    enum cap_result r = cap_lookup(cs, h, &s);
    if (r != CAP_OK)
        return r;
    if ((s->rights & required) != required)
        return CAP_ERR_RIGHTS;
    struct cap_object *o = reg_obj(cs->reg, s->oref); /* live: cap_lookup verified it */
    if (out_type) *out_type = (enum cap_obj_type)o->type;
    if (out_ptr)  *out_ptr  = o->ptr;
    return CAP_OK;
}

enum cap_result cap_rights(struct cap_space *cs, cap_handle h, uint32_t *out_rights)
{
    struct cap_slot *s;
    enum cap_result r = cap_lookup(cs, h, &s);
    if (r != CAP_OK)
        return r;
    if (out_rights) *out_rights = s->rights;
    return CAP_OK;
}

enum cap_result cap_badge(struct cap_space *cs, cap_handle h, uint64_t *out_badge)
{
    struct cap_slot *s;
    enum cap_result r = cap_lookup(cs, h, &s);
    if (r != CAP_OK)
        return r;
    if (out_badge) *out_badge = s->badge;
    return CAP_OK;
}

enum cap_result cap_derive(struct cap_space *cs, cap_handle h, uint32_t new_rights,
                           cap_handle *out)
{
    if (!out)
        return CAP_ERR_PARAM;
    struct cap_slot *s;
    enum cap_result r = cap_lookup(cs, h, &s);
    if (r != CAP_OK)
        return r;
    if (!(s->rights & CAP_RIGHT_DERIVE))
        return CAP_ERR_RIGHTS;
    if (new_rights & ~s->rights)         /* any bit the parent lacks -> amplification */
        return CAP_ERR_AMPLIFY;
    cap_handle nh = cap_install(cs, s->oref, new_rights, s->badge);
    if (nh == CAP_NULL)
        return CAP_ERR_NOSPACE;
    *out = nh;
    return CAP_OK;
}

enum cap_result cap_delegate(struct cap_space *src, cap_handle h,
                             struct cap_space *dst, uint32_t new_rights,
                             cap_handle *out)
{
    if (!src || !dst || !out)
        return CAP_ERR_PARAM;
    if (src->reg != dst->reg)            /* capabilities are registry-relative */
        return CAP_ERR_PARAM;
    struct cap_slot *s;
    enum cap_result r = cap_lookup(src, h, &s);
    if (r != CAP_OK)
        return r;
    if (!(s->rights & CAP_RIGHT_GRANT))
        return CAP_ERR_RIGHTS;
    if (new_rights & ~s->rights)
        return CAP_ERR_AMPLIFY;
    cap_handle nh = cap_install(dst, s->oref, new_rights, s->badge);
    if (nh == CAP_NULL)
        return CAP_ERR_NOSPACE;
    *out = nh;
    return CAP_OK;
}

enum cap_result cap_revoke(struct cap_space *cs, cap_handle h)
{
    struct cap_slot *s;
    enum cap_result r = cap_lookup(cs, h, &s);
    if (r != CAP_OK)
        return r;
    if (!(s->rights & CAP_RIGHT_REVOKE))
        return CAP_ERR_RIGHTS;
    return cap_object_revoke(cs->reg, s->oref);
}

enum cap_result cap_delete(struct cap_space *cs, cap_handle h)
{
    struct cap_slot *s;
    enum cap_result r = decode_slot(cs, h, &s); /* not cap_lookup: delete dead caps too */
    if (r != CAP_OK)
        return r;
    s->obj_type = CAP_OBJ_NULL;
    s->rights = 0;
    s->oref = -1;
    s->obj_gen = 0;
    s->badge = 0;
    s->slot_gen++;                   /* invalidate the old handle for good */
    if (s->slot_gen == 0)
        s->slot_gen = 1;
    cs->in_use--;
    return CAP_OK;
}

/* ===================================================================== */
/* Kernel glue: builds a registry and two protection domains, runs a boot  */
/* self-test that exercises every security property, and prints the result.*/
/* Excluded from the host unit-test build by CAP_HOST_TEST.                 */
/* ===================================================================== */
#ifndef CAP_HOST_TEST

#include "serial.h"

static struct cap_registry g_cap_reg;
static struct cap_space     g_cap_kernel; /* a privileged protection domain */
static struct cap_space     g_cap_user;   /* a sandboxed protection domain */
static int                  g_cap_object; /* stands in for a real kernel object */

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

void cap_selftest(void)
{
    cap_registry_init(&g_cap_reg);
    cap_space_init(&g_cap_kernel, &g_cap_reg);
    cap_space_init(&g_cap_user, &g_cap_reg);

    int ok = 1;

    /* An object whose ceiling excludes EXECUTE (to prove the clamp later). */
    uint32_t ceiling = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT |
                       CAP_RIGHT_DERIVE | CAP_RIGHT_REVOKE;
    int oref = cap_object_create(&g_cap_reg, CAP_OBJ_TEST, 0x7357,
                                 &g_cap_object, ceiling);
    if (oref < 0) ok = 0;

    /* 1. No ambient authority: a fabricated handle names nothing. */
    enum cap_obj_type ty; void *p;
    if (cap_resolve(&g_cap_user, 0x00010001u, CAP_RIGHT_READ, &ty, &p) == CAP_OK)
        ok = 0;

    /* The trusted root mints a full capability; EXECUTE is clamped away because
     * the object's ceiling never allowed it. */
    cap_handle kcap = cap_install(&g_cap_kernel, oref, CAP_RIGHTS_ALL, 0xBADC0DEu);
    if (kcap == CAP_NULL) ok = 0;
    uint32_t rr = 0;
    if (cap_rights(&g_cap_kernel, kcap, &rr) != CAP_OK) ok = 0;
    if (rr & CAP_RIGHT_EXECUTE) ok = 0; /* clamped to the object ceiling */
    if (cap_check(&g_cap_kernel, kcap, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != CAP_OK) ok = 0;
    if (cap_resolve(&g_cap_kernel, kcap, CAP_RIGHT_WRITE, &ty, &p) != CAP_OK) ok = 0;
    if (p != &g_cap_object) ok = 0; /* a held cap yields the real object */

    /* 2. Attenuation: a read-only child cannot write. */
    cap_handle rocap;
    if (cap_derive(&g_cap_kernel, kcap, CAP_RIGHT_READ, &rocap) != CAP_OK) ok = 0;
    if (cap_check(&g_cap_kernel, rocap, CAP_RIGHT_READ) != CAP_OK) ok = 0;
    if (cap_check(&g_cap_kernel, rocap, CAP_RIGHT_WRITE) != CAP_ERR_RIGHTS) ok = 0;

    /* 3. No amplification: a child that keeps DERIVE but not WRITE still cannot
     *    mint a WRITE capability. */
    cap_handle rdcap, bad;
    if (cap_derive(&g_cap_kernel, kcap, CAP_RIGHT_READ | CAP_RIGHT_DERIVE, &rdcap) != CAP_OK) ok = 0;
    if (cap_derive(&g_cap_kernel, rdcap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_DERIVE, &bad)
            != CAP_ERR_AMPLIFY) ok = 0;

    /* 4. Explicit delegation across domains requires GRANT and attenuates. */
    cap_handle ucap;
    if (cap_delegate(&g_cap_kernel, kcap, &g_cap_user, CAP_RIGHT_READ, &ucap) != CAP_OK) ok = 0;
    if (cap_check(&g_cap_user, ucap, CAP_RIGHT_READ) != CAP_OK) ok = 0;
    if (cap_check(&g_cap_user, ucap, CAP_RIGHT_WRITE) != CAP_ERR_RIGHTS) ok = 0;
    /* A capability without GRANT cannot be delegated. */
    cap_handle nope;
    if (cap_delegate(&g_cap_kernel, rocap, &g_cap_user, CAP_RIGHT_READ, &nope) != CAP_ERR_RIGHTS) ok = 0;

    /* 5. Isolation: a capability that lives in the kernel domain cannot be used
     *    from the user domain, and the user's whole authority is the single
     *    capability it was delegated -- nothing more. (Handles index the
     *    holder's own space, so rocap, a kernel-only handle, names an empty slot
     *    here rather than reaching across the domain boundary.) */
    if (cap_check(&g_cap_user, rocap, CAP_RIGHT_READ) != CAP_ERR_BADHANDLE) ok = 0;
    if (cap_space_count(&g_cap_user) != 1) ok = 0;

    unsigned minted = cap_space_count(&g_cap_kernel);

    /* 6. Revocation cascade: revoking the object kills every capability to it —
     *    the revoker's own, its derived children, and the copy delegated into
     *    another domain — all at once. */
    if (cap_revoke(&g_cap_kernel, kcap) != CAP_OK) ok = 0;
    if (cap_check(&g_cap_kernel, kcap, CAP_RIGHT_READ) != CAP_ERR_REVOKED) ok = 0;
    if (cap_check(&g_cap_kernel, rocap, CAP_RIGHT_READ) != CAP_ERR_REVOKED) ok = 0;
    if (cap_check(&g_cap_user, ucap, CAP_RIGHT_READ) != CAP_ERR_REVOKED) ok = 0;

    if (ok) {
        serial_write("[CAP][SELFTEST] PASS: no ambient authority; "
                     "attenuation/delegation/revocation enforced (objs=");
        put_dec(cap_object_count(&g_cap_reg));
        serial_write(", caps minted=");
        put_dec(minted);
        serial_write(")\r\n");
    } else {
        serial_write("[CAP][SELFTEST] FAIL\r\n");
    }
}

void cap_init(void)
{
    serial_write("[CAP] Initializing capability system (object-capability model)\r\n");
    cap_selftest();
}

#endif /* CAP_HOST_TEST */
