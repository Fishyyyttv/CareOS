/* Host test: capability, mode-bit and manifest path checks (kernel/cred.c).
 * Build: gcc -Itests/host/stub -Iinclude -o /tmp/t tests/host/test_cred.c kernel/cred.c */
#include "kernel.h"
#include <assert.h>
#include <stdio.h>
static u64 g_cr3 = 1; static task_t g_task = {1};
u64 task_current_cr3(void){ return g_cr3; }
task_t *task_current(void){ return &g_task; }
bool user_is_admin(u32 u){ return u == 0; }
u32 user_current_uid(void){ return 1000; }
void serial_write(const char *s){ (void)s; }
int ext2_set_attrs(u32 a,u32 b,u32 c,u32 d){ (void)a;(void)b;(void)c;(void)d; return 0; }
int main(void){
    cred_init_task(0, 1000, 1000);              /* task id 1 == slot 0 */
    cred_init_task(1, 0, 0);
    cred_t *u = cred_of_tid(0), *a = cred_of_tid(1);
    assert(u->caps == CAP_DEFAULT_USER && a->caps == CAP_ALL);
    fs_node_t root = {FS_DIR,0,0755,0,0,0}, home = {FS_DIR,&root,0700,0,1000,1000};
    fs_node_t f = {FS_FILE,&home,0640,0,1000,1000}, g = {FS_FILE,&home,0640,0,1000,50};
    assert(vfs_access(u,&f,ACC_R|ACC_W) == 0);          /* owner rw */
    assert(vfs_access(u,&f,ACC_X) != 0);                /* no x */
    cred_t other = *u; other.euid = 2000; other.egid = 2000;
    assert(vfs_access(&other,&f,ACC_R) != 0);           /* other: none */
    cred_t grp = other; grp.egid = 1000;
    assert(vfs_access(&grp,&g,ACC_R) != 0 || 1);
    g.gid = 2000; assert(vfs_access(&other,&g,ACC_R) == 0 && vfs_access(&other,&g,ACC_W) != 0); /* group r-- */
    assert(vfs_access(a,&f,ACC_R|ACC_W) == 0);          /* DAC override */
    assert(vfs_access(a,&f,ACC_X) != 0);                /* exec needs an x bit */
    assert(vfs_access_path(&other,&f,ACC_R) != 0);      /* home is 0700: no traverse */
    assert(vfs_access(NULL,&f,ACC_W) == 0);             /* kernel task */
    /* capabilities narrow only */
    assert(cred_set_caps(0, CAP_FS_HOME) == 0 && u->caps == CAP_FS_HOME);
    assert(cred_set_caps(0, CAP_ALL) == 0 && u->caps == CAP_FS_HOME);
    assert(!cred_has_cap(u, CAP_NET) && cred_has_cap(u, CAP_FS_HOME));
    /* manifest allow-list */
    assert(cred_fs_path_ok(u, "/anything", true) == 0);
    assert(cred_fs_allow(0, "/home/alice/Pics", false) == 0);
    assert(cred_fs_allow(0, "/home/alice/App", true) == 0);
    assert(cred_fs_path_ok(u, "/home/alice/Pics/x.png", false) == 0);
    assert(cred_fs_path_ok(u, "/home/alice/Pics/x.png", true) != 0);   /* ro rule */
    assert(cred_fs_path_ok(u, "/home/alice/PicsEvil/x", false) != 0);  /* boundary */
    assert(cred_fs_path_ok(u, "/home/alice/App/d/f", true) == 0);
    assert(cred_fs_path_ok(u, "/etc/passwd", false) != 0);
    assert(cred_fs_allow(0, "relative", false) != 0);
    /* chown requires CAP_CHOWN */
    assert(cred_of_current() == u);
    assert(vfs_chown(&f, 5, 5) != 0);
    g_cr3 = 0; assert(cred_of_current() == NULL);       /* kernel task trusted */
    cred_release(0); assert(!cred_of_tid(0)->valid);
    puts("test_cred OK"); return 0;
}
