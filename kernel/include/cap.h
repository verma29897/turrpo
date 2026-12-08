/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_CAP_H
#define TURRPO_CAP_H

#include <stdint.h>

#define CAP_SPACE_SLOTS   32u   /* capabilities per protection domain */
#define CAP_MAX_OBJECTS   32u   /* live kernel objects a registry can name */

/* A capability handle is (slot_index << 16) | slot_generation. Generations are
 * never zero for a live slot, so the all-zero handle is always invalid. */
typedef uint32_t cap_handle;
#define CAP_NULL ((cap_handle)0)

/* Object kinds a capability can name. The engine never dereferences the object,
 * it only enforces holding and rights, so adding a kind needs no engine change.
 * CAP_OBJ_NULL marks a free registry or capability-slot entry. */
enum cap_obj_type {
    CAP_OBJ_NULL = 0,
    CAP_OBJ_MEMORY,    /* a physical/virtual memory region */
    CAP_OBJ_FILE,      /* a VFS file / vnode */
    CAP_OBJ_DEVICE,    /* a block or char device */
    CAP_OBJ_NETIF,     /* a network interface */
    CAP_OBJ_ENDPOINT,  /* an IPC endpoint (future) */
    CAP_OBJ_CSPACE,    /* a capability space (for delegation management) */
    CAP_OBJ_TEST       /* used only by the self-tests */
};

/* Rights are a bitmask; derive/delegate may only clear bits, never set them. */
enum cap_rights {
    CAP_RIGHT_READ    = 1u << 0,
    CAP_RIGHT_WRITE   = 1u << 1,
    CAP_RIGHT_EXECUTE = 1u << 2,
    CAP_RIGHT_MAP     = 1u << 3,  /* may map the object into an address space */
    CAP_RIGHT_GRANT   = 1u << 4,  /* may delegate this capability to another domain */
    CAP_RIGHT_DERIVE  = 1u << 5,  /* may mint attenuated children in this domain */
    CAP_RIGHT_REVOKE  = 1u << 6,  /* may revoke the underlying object */
    CAP_RIGHT_DESTROY = 1u << 7   /* may destroy the underlying object */
};
#define CAP_RIGHTS_ALL 0xffu

enum cap_result {
    CAP_OK = 0,
    CAP_ERR_PARAM,      /* null argument, bad object ref, or cross-registry delegate */
    CAP_ERR_NOSPACE,    /* capability slots or object table full */
    CAP_ERR_BADHANDLE,  /* handle names no live slot (forged, stale, or deleted) */
    CAP_ERR_REVOKED,    /* the object was revoked or destroyed; the capability is dead */
    CAP_ERR_RIGHTS,     /* the capability lacks a required right */
    CAP_ERR_AMPLIFY     /* attempted to add a right the parent did not hold */
};

const char *cap_strerror(enum cap_result r);

/* ---- object registry (one per system; shared by all capability spaces) ---- */

struct cap_object {
    uint16_t type;        /* enum cap_obj_type; CAP_OBJ_NULL = free entry */
    uint32_t generation;  /* bumped on revoke/destroy/reuse; caps carry the gen they were minted at */
    uint32_t max_rights;  /* ceiling: no capability to this object may exceed it */
    uint64_t id;          /* object identity (informational) */
    void    *ptr;         /* opaque kernel object pointer */
};

struct cap_registry {
    struct cap_object objs[CAP_MAX_OBJECTS];
    unsigned          count; /* high-water mark of slots ever used */
};

void cap_registry_init(struct cap_registry *reg);

/* Register a live object; returns its ref (>= 0) or -1 if the table is full.
 * Generation starts non-zero and only ever increases for a given slot (so a
 * capability minted against an old incarnation can never match a reused slot). */
int cap_object_create(struct cap_registry *reg, enum cap_obj_type type,
                      uint64_t id, void *ptr, uint32_t max_rights);

/* Revoke: bump the object's generation so every outstanding capability to it,
 * in every capability space, fails its next lookup. The object stays registered
 * (it can still be destroyed afterwards). */
enum cap_result cap_object_revoke(struct cap_registry *reg, int oref);

/* Destroy: revoke, then free the registry slot for reuse. */
enum cap_result cap_object_destroy(struct cap_registry *reg, int oref);

/* Number of live (non-destroyed) objects. */
unsigned cap_object_count(const struct cap_registry *reg);

/* ---- capability space (one per protection domain) ---- */

struct cap_slot {
    uint16_t obj_type;  /* CAP_OBJ_NULL = empty slot */
    uint16_t slot_gen;  /* per-slot generation; advances on delete -> unforgeable handles */
    uint32_t rights;    /* this capability's rights (<= the object's ceiling) */
    int32_t  oref;      /* object-registry index */
    uint32_t obj_gen;   /* object generation captured when this cap was minted */
    uint64_t badge;     /* caller-assigned tag, returned on lookup */
};

struct cap_space {
    struct cap_registry *reg;                 /* shared object registry */
    struct cap_slot      slots[CAP_SPACE_SLOTS];
    unsigned             in_use;              /* occupied slots (live or revoked) */
};

void     cap_space_init(struct cap_space *cs, struct cap_registry *reg);
unsigned cap_space_count(const struct cap_space *cs);

/* Mint a fresh capability to object `oref` in `cs`. This is the trusted root
 * operation: an object's creator installs the first capability to it. The
 * requested rights are clamped to the object's ceiling. Returns a handle, or
 * CAP_NULL on failure (bad object, or the space is full). */
cap_handle cap_install(struct cap_space *cs, int oref, uint32_t rights, uint64_t badge);

/* The enforcement boundary. Succeeds only if `cs` holds a live capability named
 * by `h` that carries every bit in `required`. */
enum cap_result cap_check(struct cap_space *cs, cap_handle h, uint32_t required);

/* Resolve a handle to its underlying kernel object, but only through a live
 * capability holding `required`. This is the ONLY way a subsystem obtains the
 * object: no capability, no object. */
enum cap_result cap_resolve(struct cap_space *cs, cap_handle h, uint32_t required,
                            enum cap_obj_type *out_type, void **out_ptr);

/* Query a live capability's current rights / badge. */
enum cap_result cap_rights(struct cap_space *cs, cap_handle h, uint32_t *out_rights);
enum cap_result cap_badge(struct cap_space *cs, cap_handle h, uint64_t *out_badge);

/* Mint an attenuated child of `h` in the SAME capability space. Requires
 * CAP_RIGHT_DERIVE on the parent; `new_rights` must be a subset of the parent's
 * rights (any extra bit is CAP_ERR_AMPLIFY). */
enum cap_result cap_derive(struct cap_space *cs, cap_handle h, uint32_t new_rights,
                           cap_handle *out);

/* Copy `h` from `src` into `dst` (a different protection domain), attenuated to
 * `new_rights`. Requires CAP_RIGHT_GRANT on the source capability; `new_rights`
 * must be a subset of its rights. `src` and `dst` must share one object
 * registry (capabilities are registry-relative). */
enum cap_result cap_delegate(struct cap_space *src, cap_handle h,
                             struct cap_space *dst, uint32_t new_rights,
                             cap_handle *out);

/* Revoke the object named by `h` (requires CAP_RIGHT_REVOKE): every capability
 * to that object, everywhere — children, delegated copies, and this one — dies. */
enum cap_result cap_revoke(struct cap_space *cs, cap_handle h);

/* Drop a single capability (close this handle). The slot generation advances so
 * the handle can never name a capability again. Succeeds even for a revoked
 * capability, so a domain can reclaim dead slots. */
enum cap_result cap_delete(struct cap_space *cs, cap_handle h);

/* ---- kernel glue (excluded from the host build by CAP_HOST_TEST) ---- */

void cap_init(void);     /* build a registry + domains, run the boot self-test */
void cap_selftest(void); /* prints [CAP][SELFTEST] PASS or FAIL */

#endif /* TURRPO_CAP_H */
