/* =============================================================================
 * CareOS - include/cred.h
 * Per-process credentials, capability mask, filesystem path allow-list and the
 * mode-bit access check used by the VFS and the syscall layer.
 *
 * Kernel-mode tasks (task_current_cr3() == 0: GUI, shell, drivers) are trusted
 * and never restricted. Everything below only constrains ring-3 tasks.
 * ============================================================================= */
#ifndef CAREOS_CRED_H
#define CAREOS_CRED_H

/* Capability bits (cred_t.caps). */
#define CAP_DAC_OVERRIDE  (1u << 0)  /* bypass rwx mode bits (admin)            */
#define CAP_CHOWN         (1u << 1)  /* chown / change ownership (admin)        */
#define CAP_FS_HOME       (1u << 2)  /* read/write inside own home directory    */
#define CAP_FS_SYSTEM     (1u << 3)  /* read-only access to /System             */
#define CAP_NET           (1u << 4)  /* network access        (hook, see audit) */
#define CAP_AUDIO         (1u << 5)  /* audio output/capture  (hook, see audit) */
#define CAP_ADMIN         (1u << 6)  /* misc privileged ops                     */
#define CAP_ALL           0x7Fu
#define CAP_DEFAULT_USER  (CAP_FS_HOME | CAP_FS_SYSTEM | CAP_NET | CAP_AUDIO)
#define CAP_DEFAULT_ADMIN CAP_ALL

#define CRED_FS_RULES 4
#define CRED_FS_PATH  64
#define CRED_NOBODY   65534u

typedef struct {
    bool valid;
    u32  uid, gid, euid, egid;
    u32  caps;
    u32  umask;
    bool fs_restricted;              /* manifest allow-list active            */
    u8   fs_nrules;
    struct { char prefix[CRED_FS_PATH]; bool write; } fs_rules[CRED_FS_RULES];
} cred_t;

/* Access request bits (same as rwx). */
#define ACC_R 4
#define ACC_W 2
#define ACC_X 1

/* Lifecycle (called from syscall_prepare / syscall_release). */
void   cred_init_task(int tid, u32 uid, u32 gid);
void   cred_release(int tid);
cred_t *cred_of_current(void);      /* NULL for kernel tasks (trusted)        */
cred_t *cred_of_tid(int tid);

/* Manifest hooks: narrow a task's rights from an app manifest. */
int  cred_set_caps(int tid, u32 caps);              /* caps &= current caps   */
int  cred_fs_allow(int tid, const char *prefix, bool write); /* enables restriction */

/* Queries. */
bool cred_has_cap(const cred_t *c, u32 cap);
bool cred_current_has_cap(u32 cap);                 /* true for kernel tasks  */
int  cred_fs_path_ok(const cred_t *c, const char *canonical, bool write); /* 0 / -13 */

/* Mode-bit check of one node. 0 ok, -13 (EACCES) denied. */
int  vfs_access(const cred_t *c, const fs_node_t *n, u32 want);
/* Same, but also requires search (x) on every ancestor directory. */
int  vfs_access_path(const cred_t *c, const fs_node_t *n, u32 want);
/* Enforcement hook used inside VFS mutators; always true for kernel tasks. */
bool vfs_enforce(const fs_node_t *n, u32 want);

int  vfs_chmod(fs_node_t *n, u32 mode);             /* persists on ext2 nodes */
int  vfs_chown(fs_node_t *n, u32 uid, u32 gid);
void vfs_set_owner_current(fs_node_t *n);           /* stamp new node's owner */

/* Audit trail of denials (serial + small ring buffer). */
void cred_audit_deny(const char *syscall, const char *why);
u32  cred_audit_count(void);

int ext2_set_attrs(u32 ino, u32 mode_bits, u32 uid, u32 gid); /* kernel/ext2.c */

#endif /* CAREOS_CRED_H */
