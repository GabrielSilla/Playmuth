/* Cooperative replacement: no signals, no killing a PID, no lock-file unlink. */
#include <stdatomic.h>
static atomic_int reload_stopping;
static atomic_int monitor_stopping;
static char reload_owner[33];
static char reload_request_path[PATH_MAX];
static const char *reload_stage="initialization";
static int reload_error;
static int reload_hex(const char *s) {
    if(strlen(s)!=32)return 0;
    for(int i=0;i<32;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;
    return 1;
}
static int reload_read_owner(int fd,char token[33]) {
    char text[128]={0},tail;long pid;
    ssize_t n=pread(fd,text,sizeof text-1,0);if(n<=0)return -1;
    return sscanf(text,"SAVE-BKP RELOAD/1 %ld %32s %c",&pid,token,&tail)==2&&pid>0&&reload_hex(token)?0:-1;
}
static int reload_write_owner(int fd) {
    /* FreeBSD/SDK routine can use the kernel random sysctl; no device path assumption. */
    unsigned char random[16];arc4random_buf(random,sizeof random);
    for(unsigned i=0;i<sizeof random;i++)snprintf(reload_owner+2*i,3,"%02x",random[i]);
    char text[128];int n=snprintf(text,sizeof text,"SAVE-BKP RELOAD/1 %ld %s\n",(long)getpid(),reload_owner);
    reload_stage="truncate owner record";if(ftruncate(fd,0))return -1;
    reload_stage="seek owner record";if(lseek(fd,0,SEEK_SET)<0)return -1;
    reload_stage="write owner record";if(writeall(fd,text,(size_t)n))return -1;
    reload_stage="sync owner record";if(fsync(fd))return -1;
    return 0;
}
static int reload_requested(void) {
    if(!reload_request_path[0]||!reload_owner[0])return 0;
    int fd=open(reload_request_path,O_RDONLY|O_NOFOLLOW);if(fd<0)return 0;
    char token[34]={0};ssize_t n=read(fd,token,sizeof token-1);close(fd);
    if(n!=33||token[32]!='\n')return 0;
    token[32]=0;return !strcmp(token,reload_owner);
}
/* Returns lock fd on ownership, -2 for legacy owner, -3 for another updater,
   -4 on timeout. A request already accepted may still finish shutting down. */
static int reload_acquire(const char *directory_path,unsigned timeout_ms) {
    reload_error=0;reload_stage="control paths";
    char path[PATH_MAX],guard_path[PATH_MAX];
    if(join(path,directory_path,"daemon.lock")||join(guard_path,directory_path,"reload.guard")||join(reload_request_path,directory_path,"reload.request"))return -1;
    reload_stage="open reload guard";
    int guard=open(guard_path,O_CREAT|O_RDWR|O_NOFOLLOW,0600);
    if(guard<0){reload_error=errno;return -1;}
    reload_stage="lock reload guard";
    if(flock(guard,LOCK_EX|LOCK_NB)){reload_error=errno;close(guard);return reload_error==EAGAIN||reload_error==EWOULDBLOCK?-3:-1;}
    reload_stage="open daemon lock";
    int fd=open(path,O_CREAT|O_RDWR|O_NOFOLLOW,0600),result=-1;
    if(fd<0)goto done;
    reload_stage="lock daemon";
    if(flock(fd,LOCK_EX|LOCK_NB)) {
        if(errno!=EWOULDBLOCK&&errno!=EAGAIN)goto done;
        reload_stage="read existing owner";
        char previous[33];if(reload_read_owner(fd,previous)){result=-2;goto done;}
        char temp[PATH_MAX];
        if(snprintf(temp,sizeof temp,"%s/request-%ld.tmp",directory_path,(long)getpid())>=(int)sizeof temp)goto done;
        reload_stage="create replacement request";
        int out=open(temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(out<0)goto done;
        char request[34];snprintf(request,sizeof request,"%s\n",previous);
        reload_stage="publish replacement request";
        int error=writeall(out,request,33)||fsync(out);if(close(out))error=1;
        if(error||rename(temp,reload_request_path)){unlink(temp);goto done;}
        reload_stage="wait for existing owner";
        unsigned elapsed=0;
        for(;;) {
            if(!flock(fd,LOCK_EX|LOCK_NB))break;
            if(errno!=EWOULDBLOCK&&errno!=EAGAIN)goto done;
            if(elapsed>=timeout_ms){result=-4;goto done;}
            usleep(100000);elapsed+=100;
        }
    }
    if(reload_write_owner(fd))goto done;
    result=fd;fd=-1;
done:
    if(result<0)reload_error=errno;
    if(fd>=0)close(fd);
    close(guard);return result;
}
