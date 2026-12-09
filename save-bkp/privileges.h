/* Temporary credentials for this payload PID only. SDK supplies firmware access. */
typedef struct {
    uid_t uid,ruid,svuid;
    uint64_t auth;
    uint8_t caps[16];
    int saved;
    const char *failure;
    int failure_code;
} BkpPrivileges;
static int bkp_privileges_leave(BkpPrivileges *p) {
    if(!p->saved)return 0;
    pid_t pid=getpid();int bad=0;
    if(kernel_set_ucred_uid(pid,p->uid))bad=1;
    if(kernel_set_ucred_ruid(pid,p->ruid))bad=1;
    if(kernel_set_ucred_svuid(pid,p->svuid))bad=1;
    if(kernel_set_ucred_caps(pid,p->caps))bad=1;
    if(kernel_set_ucred_authid(pid,p->auth))bad=1;
    uint8_t check[16];
    if(kernel_get_ucred_uid(pid)!=p->uid||kernel_get_ucred_ruid(pid)!=p->ruid||kernel_get_ucred_svuid(pid)!=p->svuid||kernel_get_ucred_authid(pid)!=p->auth||kernel_get_ucred_caps(pid,check)||memcmp(check,p->caps,16))bad=1;
    if(!bad)p->saved=0;
    return bad?-1:0;
}
static int bkp_privileges_enter(BkpPrivileges *p) {
    memset(p,0,sizeof *p);pid_t pid=getpid();
    p->uid=kernel_get_ucred_uid(pid);p->ruid=kernel_get_ucred_ruid(pid);p->svuid=kernel_get_ucred_svuid(pid);p->auth=kernel_get_ucred_authid(pid);
    p->failure="snapshot credentials";
    int rc=kernel_get_ucred_caps(pid,p->caps);
    if(!p->auth||p->auth==UINT64_MAX||rc){p->failure_code=rc?rc:-1;return -1;}
    p->saved=1;
    uint8_t caps[16];memcpy(caps,p->caps,16);caps[7]|=0x40;
    int bad=0;
    p->failure="set mount authid";rc=kernel_set_ucred_authid(pid,0x4800000000000010ULL);if(rc)bad=1;
    if(!bad){p->failure="set mount caps";rc=kernel_set_ucred_caps(pid,caps);if(rc)bad=1;}
    if(!bad){p->failure="set effective uid";rc=kernel_set_ucred_uid(pid,0);if(rc)bad=1;}
    if(!bad){p->failure="set real uid";rc=kernel_set_ucred_ruid(pid,0);if(rc)bad=1;}
    if(!bad){p->failure="set saved uid";rc=kernel_set_ucred_svuid(pid,0);if(rc)bad=1;}
    if(!bad&&(kernel_get_ucred_uid(pid)!=0||kernel_get_ucred_ruid(pid)!=0||kernel_get_ucred_svuid(pid)!=0)){p->failure="verify root credentials";rc=-1;bad=1;}
    p->failure_code=rc;
    if(bad){bkp_privileges_leave(p);return -1;}
    return 0;
}
