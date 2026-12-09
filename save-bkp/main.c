/* Save-BKP 0.6.5: GPL-3.0-or-later. Backup is read-only at source; restore is explicit. */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static FILE *inventory;
static pthread_mutex_t ui_mutex=PTHREAD_MUTEX_INITIALIZER;
static unsigned long long ui_files,ui_bytes;
#ifndef BKP_TEST
static pthread_mutex_t operation_mutex=PTHREAD_MUTEX_INITIALIZER;
static int ui_copying;
static int ui_restoring;
static char ui_title[10];
#endif
#ifndef BKP_TEST
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/proc.h>
#include <sys/user.h>
#include <sys/sysctl.h>
#endif

static int join(char out[PATH_MAX], const char *a, const char *b) {
    int n = snprintf(out, PATH_MAX, "%s/%s", a, b);
    return n < 0 || n >= PATH_MAX ? -1 : 0;
}
static int directory(const char *p) {
    struct stat s;
    return !lstat(p, &s) && S_ISDIR(s.st_mode);
}
static int mkdirs(const char *p) {
    char b[PATH_MAX];
    if (strlen(p) >= sizeof b) return -1;
    strcpy(b,p);
    for (char *c=b+1; ; ++c) {
        if (*c=='/' || !*c) {
            char keep=*c; *c=0;
            if (mkdir(b,0700) && (errno!=EEXIST || !directory(b))) return -1;
            *c=keep; if (!keep) break;
        }
    }
    return 0;
}
static int writeall(int fd,const void *buf,size_t size) {
    const char *p=buf;
    while(size) {
        ssize_t n=write(fd,p,size);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return -1;
        p+=n; size-=(size_t)n;
    }
    return 0;
}
#include "reload.h"
static int same_stat(const struct stat *a,const struct stat *b) {
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino &&
        a->st_size==b->st_size && a->st_mtim.tv_sec==b->st_mtim.tv_sec &&
        a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
/* Compare every byte after fsync; a checksum alone would not prove save validity. */
static int copyfile(const char *src,const char *dst) {
    int in=-1,out=-1,check=-1,ok=-1;
    struct stat before,after;
    unsigned char *buffers=malloc(2*65536);
    if(!buffers)return -1;
    unsigned char *a=buffers,*b=buffers+65536;
    in=open(src,O_RDONLY|O_NOFOLLOW);
    if(in<0 || fstat(in,&before) || !S_ISREG(before.st_mode)) goto done;
    out=open(dst,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(out<0) goto done;
    for(;;) {
        ssize_t n=read(in,a,65536);
        if(n<0 && errno==EINTR) continue;
        if(n<0) goto done;
        if(!n) break;
        if(writeall(out,a,(size_t)n)) goto done;
    }
    if(fsync(out)) goto done;
    if(close(out)) {out=-1; goto done;} out=-1;
    check=open(dst,O_RDONLY|O_NOFOLLOW);
    if(check<0 || lseek(in,0,SEEK_SET)<0) goto done;
    for(;;) {
        ssize_t n=read(in,a,65536);
        if(n<0 && errno==EINTR) continue;
        if(n<0) goto done;
        size_t got=0;
        while(got<(size_t)n) {
            ssize_t m=read(check,b+got,(size_t)n-got);
            if(m<0 && errno==EINTR) continue;
            if(m<=0) goto done;
            got+=(size_t)m;
        }
        if(memcmp(a,b,(size_t)n)) goto done;
        if(!n) {if(read(check,b,1)!=0) goto done; break;}
    }
    if(fstat(in,&after) || !same_stat(&before,&after)) goto done;
    if(inventory && fprintf(inventory,"%lld\t%s\n",(long long)before.st_size,src)<0)goto done;
    pthread_mutex_lock(&ui_mutex);
    ++ui_files;ui_bytes+=(unsigned long long)before.st_size;
    pthread_mutex_unlock(&ui_mutex);
    ok=0;
done:
    if(in>=0) close(in);
    if(out>=0) close(out);
    if(check>=0) close(check);
    free(buffers);
    return ok;
}
static int tree(const char *src,const char *dst,unsigned depth) {
    struct stat before,after;
    if(depth>32 || lstat(src,&before)) return -1;
    if(S_ISREG(before.st_mode)) return copyfile(src,dst);
    if(!S_ISDIR(before.st_mode)) return -1; /* fail closed on links/devices */
    DIR *d=opendir(src);
    if(!d) return -1;
    int ok=mkdirs(dst);
    struct dirent *e;
    while(!ok) {
        errno=0; e=readdir(d);
        if(!e) {if(errno) ok=-1; break;}
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        char a[PATH_MAX],b[PATH_MAX];
        if(join(a,src,e->d_name) || join(b,dst,e->d_name) || tree(a,b,depth+1)) ok=-1;
    }
    closedir(d);
    if(lstat(src,&after) || !same_stat(&before,&after)) ok=-1;
    return ok;
}

typedef struct {char title[10]; int absent,pending,present,armed;} Tracked;
#include "retention.h"
static void update_title(Tracked *t,int present,int valid_scan) {
    if(!valid_scan)return;
    if(present){t->present=1;t->absent=0;}
    else if(t->present && ++t->absent>=3){t->present=0;if(t->pending<INT_MAX)t->pending++;}
}
static void clear_pending(Tracked *items,int size) {
    for(int i=0;i<size;i++){items[i].pending=0;items[i].absent=0;items[i].armed=0;}
}
static void observe_title(Tracked *t,int present,int valid_scan,int enabled) {
    if(!valid_scan)return;
    if(!enabled){t->present=present;t->pending=0;t->absent=0;t->armed=0;return;}
    if(present&&!t->present)t->armed=1;
    int pending=t->pending;
    update_title(t,present,1);
    if(t->pending>pending&&!t->armed)t->pending=pending;
    if(!t->present)t->armed=0;
}
#ifdef BKP_TEST
int main(int argc,char **argv) {
    if(argc==2&&!strcmp(argv[1],"--pause-test")) {
        Tracked t={0};
        observe_title(&t,1,1,1);
        for(int i=0;i<3;i++)observe_title(&t,0,1,1);
        if(t.pending!=1)return 1;
        clear_pending(&t,1);if(t.pending)return 2;
        observe_title(&t,1,1,0);
        for(int i=0;i<5;i++)observe_title(&t,0,1,0);
        if(t.pending)return 3;
        /* Resuming while a preparatory game is still open must not arm it. */
        observe_title(&t,1,1,0);clear_pending(&t,1);
        observe_title(&t,1,1,1);
        for(int i=0;i<3;i++)observe_title(&t,0,1,1);
        if(t.pending)return 4;
        observe_title(&t,1,1,1);
        for(int i=0;i<3;i++)observe_title(&t,0,1,1);
        if(t.pending!=1)return 5;
        /* A game not yet observed during pause is baseline, not a new session. */
        Tracked late={0};observe_title(&late,1,1,0);
        for(int i=0;i<3;i++)observe_title(&late,0,1,1);
        return late.pending?6:0;
    }
    if(argc==6&&!strcmp(argv[1],"--reload-owner")) {
        int fd=reload_acquire(argv[2],(unsigned)atoi(argv[3]));
        if(fd<0){printf("ERROR %d\n",fd);return 1;}
        puts("READY");fflush(stdout);
        while(!reload_requested())usleep(10000);
        atomic_store(&reload_stopping,1);
        atomic_store(&monitor_stopping,1);
        usleep((unsigned)atoi(argv[4])*1000);
        FILE *f=fopen(argv[5],"a");if(f){fputs("DRAINED\n",f);fclose(f);}
        close(fd);return 0;
    }
    if(argc==5&&!strcmp(argv[1],"--prune"))return prune_snapshots(argv[2],argv[3],argv[4])?1:0;
    if(argc==2 && !strcmp(argv[1],"--state-test")) {
        Tracked t={0};
        update_title(&t,1,1); /* launch; Home/suspend still has process */
        update_title(&t,1,1);if(t.pending)return 1;
        for(int i=0;i<10;i++)update_title(&t,0,0);
        if(t.pending || !t.present)return 2;
        update_title(&t,0,1);update_title(&t,0,1);if(t.pending)return 3;
        update_title(&t,1,1);if(t.absent)return 4;
        for(int i=0;i<3;i++)update_title(&t,0,1);
        if(t.pending!=1 || t.present)return 5;
        for(int i=0;i<10;i++)update_title(&t,0,1);
        if(t.pending!=1)return 6;
        update_title(&t,1,1);
        for(int i=0;i<3;i++)update_title(&t,0,1);
        return t.pending==2 ? 0 : 7;
    }
    return argc==3 && !tree(argv[1],argv[2],0) ? 0 : 1;
}
#else
typedef struct {uint32_t app_id; uint64_t unknown; char title[14]; char rest[60];} AppInfo;
_Static_assert(__builtin_offsetof(AppInfo,title)==16,"PS5 AppInfo layout");
int sceKernelGetAppInfo(pid_t pid,AppInfo *info);
typedef struct {char reserved[45]; char message[3075];} Notification;
int sceKernelSendNotificationRequest(int,Notification *,size_t,int);
static void notify(const char *message) {
    Notification n={0}; snprintf(n.message,sizeof n.message,"Save-BKP: %s",message);
    sceKernelSendNotificationRequest(0,&n,sizeof n,0);
}
#define MAX_TITLES 256
static Tracked tracked[MAX_TITLES];
static int count,active;
static int backup_paused;
static int resume_baseline;
static unsigned long activity_epoch;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static void restore_pause(int paused) {
    pthread_mutex_lock(&mutex);backup_paused=paused;resume_baseline=!paused;++activity_epoch;clear_pending(tracked,count);pthread_mutex_unlock(&mutex);
    if(paused){int fd=open("/data/save-bkp/automatic.paused",O_CREAT|O_WRONLY|O_NOFOLLOW,0600);if(fd>=0)close(fd);else notify("pausa ativa, mas nao foi possivel persistir a pausa para o proximo reinicio");}
    else unlink("/data/save-bkp/automatic.paused");
}
static int restore_idle(unsigned long *epoch) {
    pthread_mutex_lock(&mutex);
    int idle=!active;
    if(epoch){if(*epoch!=ULONG_MAX && *epoch!=activity_epoch)idle=0;*epoch=activity_epoch;}
    pthread_mutex_unlock(&mutex);return idle;
}
static int valid_title(const char *s) {
    if(strlen(s)!=9) return 0;
    if(strncmp(s,"CUSA",4) && strncmp(s,"PPSA",4) && strncmp(s,"FAKE",4)) return 0;
    for(int i=4;i<9;i++) if(s[i]<'0'||s[i]>'9') return 0;
    return 1;
}
static int reload_save_state(void) {
    char path[PATH_MAX];
    snprintf(path,sizeof path,"/data/save-bkp/reload-state-%ld.tmp",(long)getpid());
    int fd=open(path,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600);if(fd<0)return -1;
    FILE *out=fdopen(fd,"w");if(!out){close(fd);return -1;}
    fputs("SAVE-BKP STATE/2\n",out);
    pthread_mutex_lock(&mutex);
    fprintf(out,"BASELINE %d\n",resume_baseline);
    for(int i=0;i<count;i++)fprintf(out,"%s %d %d %d\n",tracked[i].title,tracked[i].present,tracked[i].pending,tracked[i].armed);
    pthread_mutex_unlock(&mutex);
    int error=fflush(out)||fsync(fd);if(fclose(out))error=1;
    if(error||rename(path,"/data/save-bkp/reload.state")){unlink(path);return -1;}
    return 0;
}
static void reload_load_state(void) {
    int fd=open("/data/save-bkp/reload.state",O_RDONLY|O_NOFOLLOW);if(fd<0)return;
    FILE *in=fdopen(fd,"r");if(!in){close(fd);return;}
    char line[128];
    if(!fgets(line,sizeof line,in)){fclose(in);return;}
    int v2=!strcmp(line,"SAVE-BKP STATE/2\n");
    if(!v2&&strcmp(line,"SAVE-BKP STATE/1\n")){fclose(in);return;}
    while(count<MAX_TITLES&&fgets(line,sizeof line,in)) {
        if(!strncmp(line,"BASELINE ",9)){resume_baseline=!strcmp(line,"BASELINE 1\n");continue;}
        char title[10],extra;int present,pending,armed=0;
        int fields=v2?sscanf(line,"%9s %d %d %d %c",title,&present,&pending,&armed,&extra):sscanf(line,"%9s %d %d %c",title,&present,&pending,&extra);
        if(fields!=(v2?4:3)||!valid_title(title)||(present!=0&&present!=1)||pending<0||pending>4096||(armed!=0&&armed!=1))continue;
        if(!v2)armed=present;
        int duplicate=0;for(int i=0;i<count;i++)if(!strcmp(tracked[i].title,title))duplicate=1;
        if(duplicate)continue;
        Tracked *t=&tracked[count++];strcpy(t->title,title);t->present=present;t->pending=backup_paused?0:pending;t->armed=backup_paused?0:armed;
    }
    fclose(in);
}
static int processes(char titles[MAX_TITLES][10],int *total) {
    int mib[]={CTL_KERN,KERN_PROC,KERN_PROC_PROC,0};
    size_t size=0;
    if(sysctl(mib,4,NULL,&size,NULL,0)) return -1;
    size+=16384;
    unsigned char *buf=malloc(size);
    if(!buf) return -1;
    if(sysctl(mib,4,buf,&size,NULL,0)) {free(buf); return -1;}
    *total=0;
    for(size_t offset=0;offset<size;) {
        if(size-offset<sizeof(struct kinfo_proc)) {free(buf); return -1;}
        struct kinfo_proc *ki=(void *)(buf+offset);
        if(ki->ki_structsize<(int)sizeof *ki || (size_t)ki->ki_structsize>size-offset) {free(buf);return -1;}
        AppInfo info={0};
        if(!sceKernelGetAppInfo(ki->ki_pid,&info)) {
            info.title[sizeof info.title-1]=0;
            if(valid_title(info.title)) {
                int found=0;
                for(int i=0;i<*total;i++) if(!strcmp(titles[i],info.title)) found=1;
                if(!found) {
                    if(*total==MAX_TITLES) {free(buf); return -1;}
                    memcpy(titles[(*total)++],info.title,10);
                }
            }
        }
        offset+=(size_t)ki->ki_structsize;
    }
    free(buf); return 0;
}
static void *monitor(void *unused) {
    (void)unused;
    while(!atomic_load(&monitor_stopping)) {
        char titles[MAX_TITLES][10];int n=0;
        int result=processes(titles,&n);
        pthread_mutex_lock(&mutex);
        if(result) {active=1;++activity_epoch;} /* never infer exits from failed queries */
        else {
            active=n;
            if(n)++activity_epoch;
            for(int j=0;j<n;j++) {
                int i;
                for(i=0;i<count;i++) if(!strcmp(tracked[i].title,titles[j])) break;
                if(i==count && count<MAX_TITLES) {
                    strcpy(tracked[count++].title,titles[j]);
                    FILE *log=fopen("/data/save-bkp/discovered-titles.log","a");
                    if(log){fprintf(log,"%lld %s\n",(long long)time(NULL),titles[j]);fclose(log);}
                }
            }
            for(int i=0;i<count;i++) {
                int present=0;
                for(int j=0;j<n;j++) if(!strcmp(tracked[i].title,titles[j])) present=1;
                observe_title(&tracked[i],present,1,!backup_paused&&!resume_baseline);
            }
            resume_baseline=0;
        }
        pthread_mutex_unlock(&mutex);
        sleep(2);
    }
    return NULL;
}
/* Require an actual writable exFAT USB mount, not a directory on /data. */
static int exfat(const char *type) {
    return !strcasecmp(type,"exfatfs") || !strcasecmp(type,"exfat");
}
static pthread_mutex_t usb_mutex=PTHREAD_MUTEX_INITIALIZER;
static int usb(char path[PATH_MAX],dev_t *device) {
    pthread_mutex_lock(&usb_mutex); /* getmntinfo owns a shared internal buffer */
    struct statfs *mounts=NULL; int n=getmntinfo(&mounts,MNT_NOWAIT);
    for(int i=0;i<n;i++) {
        const char *p=mounts[i].f_mntonname;
        if(strncmp(p,"/mnt/usb",8) || strlen(p)!=9 || p[8]<'0'||p[8]>'7') continue;
        if(!exfat(mounts[i].f_fstypename) || (mounts[i].f_flags&MNT_RDONLY)) continue;
        struct stat s;
        if(lstat(p,&s) || !S_ISDIR(s.st_mode)) continue;
        strcpy(path,p); *device=s.st_dev;
        pthread_mutex_unlock(&usb_mutex);return 0;
    }
    pthread_mutex_unlock(&usb_mutex);
    return -1;
}
static int still_usb(const char *root,dev_t device) {
    struct stat s;struct statfs fs;
    return !lstat(root,&s) && s.st_dev==device && !statfs(root,&fs) &&
        exfat(fs.f_fstypename) && !strcmp(root,fs.f_mntonname);
}
static int addsource(FILE *manifest,const char *base,const char *source,unsigned *number) {
    struct stat s;
    if(lstat(source,&s)) {
        int error=errno;
        fprintf(manifest,"MISSING %s (errno %d)\n",source,error);
        return error==ENOENT ? 0 : -1;
    }
    char dest[PATH_MAX];char name[32];
    snprintf(name,sizeof name,"source-%04u",++*number);
    if(join(dest,base,name)) return -1;
    fprintf(manifest,"SOURCE %s %s\n",name,source);
    return tree(source,dest,0);
}
static int sources(FILE *m,const char *base,const char *title,unsigned *number) {
    /* Raw native containers: preserve the complete user sets including metadata.
       Do not guess that a directory name equals the running PPSA/CUSA id. */
    DIR *home=opendir("/user/home");
    if(!home) return -1;
    struct dirent *e;int ok=0;
    while(!ok) {
        errno=0;e=readdir(home);if(!e) {if(errno)ok=-1;break;}
        if(e->d_name[0]=='.')continue;
        char user[PATH_MAX],src[PATH_MAX];
        if(join(user,"/user/home",e->d_name)) {ok=-1;break;}
        if(!directory(user))continue;
        const char *names[]={"savedata","savedata_meta","savedata_prospero","savedata_prospero_meta"};
        for(unsigned i=0;i<4 && !ok;i++) {
            if(join(src,user,names[i])) {ok=-1;break;}
            ok=addsource(m,base,src,number);
        }
    }
    closedir(home);
    /* These defaults are replaced (not duplicated) by a user rules.conf. */
    const char *eden[]={"/data/prosperoeden/user/nand/user/save","/data/prosperoeden/user/nand/system/save"};
    const char *playmuth[]={"/data/PC/FH2/saves","/data/PC/FH2/data/saves","/data/azimuth-ps5/saves","/data/azimuth-ps5/data/saves"};
    /* Config: TITLE|absolute save directory. Never interpret shell commands. */
    FILE *f=fopen("/data/save-bkp/rules.conf","r");
    if(!f) {
        if(errno!=ENOENT)return -1;
        const char **paths=NULL;unsigned n=0,old=*number;
        if(!strcmp(title,"PPSA99008")){paths=eden;n=sizeof eden/sizeof *eden;}
        if(!strcmp(title,"FAKE78002")){paths=playmuth;n=sizeof playmuth/sizeof *playmuth;}
        for(unsigned i=0;i<n && !ok;i++)ok=addsource(m,base,paths[i],number);
        if(n && *number==old) {
            fprintf(m,"ERROR known homebrew has no matching save path; configure rules.conf\n");
            ok=-1;
        }
        return ok;
    }
    unsigned matched=0,old=*number;
    char line[PATH_MAX+32];
    while(!ok && fgets(line,sizeof line,f)) {
        line[strcspn(line,"\r\n")]=0;
        if(!line[0]||line[0]=='#')continue;
        char *sep=strchr(line,'|');if(!sep){ok=-1;break;}*sep++=0;
        size_t len=strlen(sep);
        if(!valid_title(line)||strncmp(sep,"/data/",6)||len<7||strstr(sep,"/../")||strstr(sep,"/./")||strstr(sep,"//")||strstr(sep,"save-bkp")||!strcmp(sep+len-2,"/.")||!strcmp(sep+len-3,"/..")) {ok=-1;break;}
        if(!strcmp(title,line)){matched++;ok=addsource(m,base,sep,number);}
    }
    if(ferror(f))ok=-1;
    if((matched && *number==old) || (!matched && (!strcmp(title,"PPSA99008")||!strcmp(title,"FAKE78002")))) {
        fprintf(m,"ERROR missing homebrew rules or save paths\n");ok=-1;
    }
    fclose(f);return ok;
}
static int backup(const char *title) {
    char root[PATH_MAX],base[PATH_MAX],partial[PATH_MAX],complete[PATH_MAX],p[PATH_MAX];dev_t dev;
    if(usb(root,&dev))return -1;
    pthread_mutex_lock(&mutex);unsigned long epoch=activity_epoch;int busy=active||backup_paused;pthread_mutex_unlock(&mutex);
    if(busy)return -1;
    if(join(base,root,"save-bkp")||mkdirs(base))return -1;
    char name[96];snprintf(name,sizeof name,"%s-%lld-%ld",title,(long long)time(NULL),(long)getpid());
    if(join(complete,base,name))return -1;
    if(snprintf(partial,sizeof partial,"%s.partial",complete)>=(int)sizeof partial || mkdir(partial,0700))return -1;
    if(join(p,partial,"manifest.txt"))return -1;
    FILE *m=fopen(p,"wx");if(!m)return -1;
    char files_path[PATH_MAX];
    if(join(files_path,partial,"files.tsv")){fclose(m);return -1;}
    inventory=fopen(files_path,"wx");if(!inventory){fclose(m);return -1;}
    pthread_mutex_lock(&ui_mutex);ui_files=ui_bytes=0;ui_copying=1;strcpy(ui_title,title);pthread_mutex_unlock(&ui_mutex);
    fprintf(m,"Save-BKP 0.6.5\nTRIGGER %s\nFORMAT raw native containers + configured homebrew directories\nRESTORE_NOT_VALIDATED\n",title);
    unsigned number=0;int ok=sources(m,partial,title,&number);
    if(fflush(inventory)||fsync(fileno(inventory)))ok=-1;
    if(fclose(inventory))ok=-1;
    inventory=NULL;
    pthread_mutex_lock(&ui_mutex);
    fprintf(m,"FILES %llu\nBYTES %llu\n",ui_files,ui_bytes);
    pthread_mutex_unlock(&ui_mutex);
    pthread_mutex_lock(&mutex);int running=active || epoch!=activity_epoch;pthread_mutex_unlock(&mutex);
    if(running || !number || !still_usb(root,dev))ok=-1;
    fprintf(m,"RESULT %s\n",ok?"INCOMPLETE":"COPIED_AND_BYTE_VERIFIED");
    if(fflush(m)||fsync(fileno(m)))ok=-1;
    if(fclose(m))ok=-1;
    pthread_mutex_lock(&mutex);
    if(active||backup_paused||epoch!=activity_epoch)ok=-1;
    if(!ok && rename(partial,complete))ok=-1;
    pthread_mutex_unlock(&mutex);
    sync();
    if(!ok && still_usb(root,dev) && prune_snapshots(base,title,name)) {
        notify("nova copia salva; nao foi possivel remover algum backup antigo");
        FILE *log=fopen("/data/save-bkp/events.log","a");
        if(log){fprintf(log,"%lld %s RETENTION_FAILED_NEW_BACKUP_PRESERVED\n",(long long)time(NULL),title);fclose(log);}
    }
    pthread_mutex_lock(&ui_mutex);ui_copying=0;pthread_mutex_unlock(&ui_mutex);
    return ok;
}
static int dashboard_root(char root[PATH_MAX]) {
    char mount[PATH_MAX];dev_t dev;
    return usb(mount,&dev)||join(root,mount,"save-bkp") ? -1 : 0;
}
static void dashboard_status(FILE *out) {
    char mount[PATH_MAX];dev_t dev;int connected=!usb(mount,&dev),pending=0,running;
    pthread_mutex_lock(&mutex);running=active;
    for(int i=0;i<count;i++)pending+=tracked[i].pending;
    pthread_mutex_unlock(&mutex);
    pthread_mutex_lock(&ui_mutex);
    pthread_mutex_lock(&mutex);int paused=backup_paused;pthread_mutex_unlock(&mutex);
    fprintf(out,"{\"usb\":%s,\"active\":%d,\"pending\":%d,\"paused\":%s,\"copying\":%s,\"restoring\":%s,\"title\":\"%s\",\"files\":%llu,\"bytes\":%llu}",connected?"true":"false",running,pending,paused?"true":"false",ui_copying?"true":"false",ui_restoring?"true":"false",ui_title,ui_files,ui_bytes);
    pthread_mutex_unlock(&ui_mutex);
}
#include "dashboard.h"
int main(void) {
    int known_install=!access("/data/save-bkp/installation-known",F_OK)||!access("/data/save-bkp/events.log",F_OK);
    if(mkdirs("/data/save-bkp")) {notify("sem acesso a /data; nao iniciado");return 1;}
    notify("iniciando; se houver outra instancia compativel, aguardando ela concluir e encerrar");
    int lock=reload_acquire("/data/save-bkp",300000);
    FILE *startup=fopen("/data/save-bkp/startup.log","a");
    if(startup){fprintf(startup,"%lld Save-BKP 0.6.5 pid=%ld control=%d stage=%s errno=%d (%s)\n",(long long)time(NULL),(long)getpid(),lock,reload_stage,reload_error,strerror(reload_error));fclose(startup);}
    if(lock<0) {
        if(lock==-1){char message[256];snprintf(message,sizeof message,"falha no controle: %s (errno %d: %s). Veja /data/save-bkp/startup.log",reload_stage,reload_error,strerror(reload_error));notify(message);}
        else notify(lock==-2?"a versao antiga nao suporta troca automatica; encerre-a uma vez pelo gerenciador ou reinicie":lock==-3?"outra atualizacao ja esta em andamento":"a antiga ainda pode estar finalizando; nova nao iniciada. Aguarde e reenvie");
        return 1;
    }
    char root[PATH_MAX];dev_t dev;
    if(usb(root,&dev)) {notify("USB exFAT gravavel obrigatorio; nao iniciado");return 1;}
    backup_paused=!access("/data/save-bkp/automatic.paused",F_OK);
    if(!known_install) {
        char base[PATH_MAX];if(!join(base,root,"save-bkp")) {
            DIR *d=opendir(base);
            if(d) {
                struct dirent *e;
                while((e=readdir(d))) {
                    if(!snapshot_id(e->d_name))continue;
                    char path[PATH_MAX],title[10];memcpy(title,e->d_name,9);title[9]=0;
                    if(!join(path,base,e->d_name)&&directory(path)&&!strstr(e->d_name,".partial")&&snapshot_complete(path,title)){restore_pause(1);break;}
                }
                closedir(d);
            }
        }
        if(backup_paused)notify("USB com backups anteriores: automaticos pausados. Restaure antes de retomar no painel.");
    }
    int marker=open("/data/save-bkp/installation-known",O_CREAT|O_WRONLY|O_NOFOLLOW,0600);if(marker>=0)close(marker);
    char initial[MAX_TITLES][10];int initial_n=0;
    if(processes(initial,&initial_n)) {notify("sem acesso a lista de processos; nao iniciado");return 1;}
    reload_load_state();
    pthread_t thread; active=1;
    if(pthread_create(&thread,NULL,monitor,NULL))return 1;
    pthread_t web;
    pthread_attr_t web_attr;
    int attr_ready=!pthread_attr_init(&web_attr),web_started=0;
    if(attr_ready) {
        if(!pthread_attr_setstacksize(&web_attr,2*1024*1024))web_started=!pthread_create(&web,&web_attr,dashboard_thread,NULL);
        pthread_attr_destroy(&web_attr);
    }
    if(!web_started)notify("painel web indisponivel; backups continuam");
    unlink("/data/save-bkp/reload.state");
    notify(backup_paused?"ativo; backups automaticos PAUSADOS para preservar as copias anteriores":"ativo; backups apos fechar jogos/apps, quando nenhum titulo estiver aberto");
    for(;;) {
        for(int i=0;i<5&&!reload_requested();i++)sleep(1);
        if(reload_requested()) {
            /* This main thread has finished its backup; drain any HTTP restore. */
            atomic_store(&reload_stopping,1);
            notify("atualizacao solicitada; aguardando concluir operacoes antes de encerrar");
            if(web_started)pthread_join(web,NULL);
            atomic_store(&monitor_stopping,1);
            pthread_join(thread,NULL);
            if(reload_save_state())notify("encerrando; nao foi possivel transferir a fila de eventos para a nova instancia");
            sync();
            close(lock);
            return 0; /* OS closes sockets and releases flock on process exit. */
        }
        char title[10]={0};int index=-1;
        pthread_mutex_lock(&mutex);
        if(!active&&!backup_paused)for(int i=0;i<count;i++)if(tracked[i].pending){strcpy(title,tracked[i].title);index=i;break;}
        pthread_mutex_unlock(&mutex);
        if(index<0)continue;
        pthread_mutex_lock(&operation_mutex);
        pthread_mutex_lock(&mutex);
        int eligible=tracked[index].pending>0&&!backup_paused&&!active;
        pthread_mutex_unlock(&mutex);
        if(!eligible){pthread_mutex_unlock(&operation_mutex);continue;}
        int result=backup(title);
        pthread_mutex_unlock(&operation_mutex);
        FILE *log=fopen("/data/save-bkp/events.log","a");
        if(log){fprintf(log,"%lld %s %s\n",(long long)time(NULL),title,result?"FAILED_RETRY_IN_60S":"COPIED_VERIFIED");fclose(log);}
        if(!result) {
            pthread_mutex_lock(&mutex);if(tracked[index].pending)tracked[index].pending--;pthread_mutex_unlock(&mutex);
            notify("backup copiado e verificado no USB");
        } else {notify("backup adiado/falhou; ultimo backup preservado (ver events.log)");sleep(60);}
    }
}
#endif
