/* Explicit restoration. USB snapshots are ALWAYS opened read-only. */
#ifndef BKP_WEB_TEST
#include <sys/ioctl.h>
#include <ps5/kernel.h>
#include "privileges.h"
typedef struct {uint8_t reserved;char *budget;uint8_t padding[240];} BkpMountOpt;
typedef struct {uint8_t reserved[256];} BkpUnmountOpt;
int sceFsInitMountSaveDataOpt(BkpMountOpt *);
int sceFsMountSaveData(BkpMountOpt *,const char *,const char *,uint8_t *);
int sceFsInitUmountSaveDataOpt(BkpUnmountOpt *);
int sceFsUmountSaveData(BkpUnmountOpt *,const char *,int,int);
#endif
#define RESTORE_MAX 64
typedef struct {char source[PATH_MAX],destination[PATH_MAX];int ps4,native;} RestoreTask;
static char restore_token[33];
static void restore_trace(const char *stage,const char *detail,int code) {
#ifndef BKP_WEB_TEST
    FILE *out=fopen("/data/save-bkp/restore.log","a");if(!out)return;
    fprintf(out,"%lld pid=%ld stage=%s code=%d errno=%d detail=%s\n",(long long)time(NULL),(long)getpid(),stage,code,errno,detail?detail:"");
    fflush(out);fsync(fileno(out));fclose(out);
#else
    (void)stage;(void)detail;(void)code;
#endif
}
static int uid_valid(const char *s) {
    size_t n=strlen(s);if(n<1||n>8)return 0;
    for(size_t i=0;i<n;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;
    return 1;
}
static int console_path(char out[PATH_MAX],const char *logical) {
#ifdef BKP_WEB_TEST
    return snprintf(out,PATH_MAX,"%s/console%s",fixture,logical)>=PATH_MAX?-1:0;
#else
    if(strlen(logical)>=PATH_MAX)return -1;
    strcpy(out,logical);return 0;
#endif
}
static int path_safe(const char *s) {
    size_t n=strlen(s);
    return n>6&&!strncmp(s,"/data/",6)&&!strstr(s,"/../")&&!strstr(s,"/./")&&!strstr(s,"//")&&!strstr(s,"save-bkp")&&strcmp(s+n-2,"/.")&&strcmp(s+n-3,"/..");
}
static int no_link_parents(const char *path) {
    char p[PATH_MAX];if(strlen(path)>=sizeof p)return 0;strcpy(p,path);
    for(char *c=p+1;;c++)if(*c=='/'||!*c){char keep=*c;*c=0;struct stat s;
        if(!lstat(p,&s)){if(S_ISLNK(s.st_mode))return 0;}else if(errno!=ENOENT)return 0;
        *c=keep;if(!keep)break;
    }
    return 1;
}
static int homebrew_allowed(const char *title,const char *source) {
    if(!path_safe(source))return 0;
    char config[PATH_MAX];if(console_path(config,"/data/save-bkp/rules.conf"))return 0;
    FILE *f=fopen(config,"r");
    if(f){char line[PATH_MAX+32];int found=0;
        while(fgets(line,sizeof line,f)){line[strcspn(line,"\r\n")]=0;char *sep=strchr(line,'|');if(!sep)continue;*sep++=0;if(!strcmp(line,title)&&!strcmp(sep,source))found=1;}
        fclose(f);return found;
    }
    if(!strcmp(title,"PPSA99008"))return !strcmp(source,"/data/prosperoeden/user/nand/user/save")||!strcmp(source,"/data/prosperoeden/user/nand/system/save");
    if(!strcmp(title,"FAKE78002"))return !strcmp(source,"/data/PC/FH2/saves")||!strcmp(source,"/data/PC/FH2/data/saves")||!strcmp(source,"/data/azimuth-ps5/saves")||!strcmp(source,"/data/azimuth-ps5/data/saves");
    return 0;
}
/* Only manifest SOURCE records with a generated source-NNNN directory are read. */
static int source_line(char *line,char **leaf,char **origin) {
    if(strncmp(line,"SOURCE ",7))return 0;
    *leaf=line+7;char *sep=strchr(*leaf,' ');if(!sep)return 0;*sep++=0;
    sep[strcspn(sep,"\r\n")]=0;*origin=sep;
    if(strlen(*leaf)!=11||strncmp(*leaf,"source-",7))return 0;
    for(int i=7;i<11;i++)if((*leaf)[i]<'0'||(*leaf)[i]>'9')return 0;
    return strlen(sep)<PATH_MAX;
}
static int native_origin(const char *origin,char uid[9],int *ps4) {
    if(strncmp(origin,"/user/home/",11))return 0;
    const char *sep=strchr(origin+11,'/');if(!sep||sep-(origin+11)>8)return 0;
    size_t n=(size_t)(sep-origin-11);memcpy(uid,origin+11,n);uid[n]=0;
    if(!uid_valid(uid))return 0;
    if(!strcmp(sep,"/savedata")){*ps4=1;return 1;}
    if(!strcmp(sep,"/savedata_prospero")){*ps4=0;return 1;}
    return 0;
}
static int snapshot_manifest(const char *snapshot) {
    char path[PATH_MAX];if(join(path,snapshot,"manifest.txt"))return -1;
    return open(path,O_RDONLY|O_NOFOLLOW);
}
static int restore_plan(const char *snapshot,const char *title,const char *source_uid,const char *target_uid,RestoreTask *tasks,unsigned *count,char error[256],int *needs_local,char missing[256]) {
    *needs_local=0;missing[0]=0;
    int fd=snapshot_manifest(snapshot);if(fd<0)return -1;
    FILE *m=fdopen(fd,"r");if(!m){close(fd);return -1;}
    char line[PATH_MAX+64];*count=0;int ok=0;
    while(fgets(line,sizeof line,m)) {
        char *leaf,*origin;if(!source_line(line,&leaf,&origin))continue;
        char src[PATH_MAX];if(join(src,snapshot,leaf)||!directory(src)||!no_link_parents(src)){ok=-1;break;}
        if(!strcmp(source_uid,"homebrew")) {
            if(!homebrew_allowed(title,origin))continue;
            if(*count==RESTORE_MAX){ok=-1;break;}
            RestoreTask *t=&tasks[(*count)++];strcpy(t->source,src);t->native=0;
            if(console_path(t->destination,origin)||!no_link_parents(t->destination)){ok=-1;break;}
        } else {
            char uid[9];int ps4;
            if(!native_origin(origin,uid,&ps4)||strcmp(uid,source_uid))continue;
            char game[PATH_MAX];if(join(game,src,title)||!directory(game))continue;
            DIR *d=opendir(game);if(!d){ok=-1;break;}
            struct dirent *e;
            while((e=readdir(d))) {
                size_t len=strlen(e->d_name);
                if(strncmp(e->d_name,"sdimg_",6)||!strncmp(e->d_name,"sdimg_sce_bu_",13)||(len>4&&!strcmp(e->d_name+len-4,".bin")))continue;
                if(*count==RESTORE_MAX){ok=-1;break;}
                RestoreTask *t=&tasks[*count];t->native=1;t->ps4=ps4;
                char logical[PATH_MAX];
                int n=snprintf(logical,sizeof logical,"/user/home/%s/%s/%s/%s",target_uid,ps4?"savedata":"savedata_prospero",title,e->d_name);
                struct stat st;
                if(n<0||n>=(int)sizeof logical||join(t->source,game,e->d_name)||console_path(t->destination,logical)||!no_link_parents(t->destination)||lstat(t->source,&st)||!S_ISREG(st.st_mode)){ok=-1;break;}
                if(lstat(t->destination,&st)||!S_ISREG(st.st_mode)) {
                    *needs_local=1;snprintf(missing,256,"%s",e->d_name);
                    strcpy(error,"Antes de restaurar, abra este jogo no usuario escolhido, avance ate criar um save no mesmo slot e feche o jogo. Depois tente restaurar novamente.");ok=-1;break;
                }
                if(ps4) {
                    char key[PATH_MAX];
                    char *slash=strrchr(t->destination,'/');size_t parent=(size_t)(slash-t->destination)+1;
                    memcpy(key,t->destination,parent);
                    int written=snprintf(key+parent,PATH_MAX-parent,"%s.bin",e->d_name+6);
                    if(written<0||(size_t)written>=PATH_MAX-parent||lstat(key,&st)||!S_ISREG(st.st_mode)||st.st_size<96) {
                        *needs_local=1;snprintf(missing,256,"%.240s.bin",e->d_name+6);
                        strcpy(error,"O save local PS4 precisa da chave .bin criada pelo console. Abra o jogo no usuario escolhido, crie um save no mesmo slot, feche o jogo e tente restaurar novamente.");ok=-1;break;
                    }
                }
                ++*count;
            }
            closedir(d);if(ok)break;
        }
    }
    if(ferror(m))ok=-1;
    fclose(m);
    if(!*count&&!ok){strcpy(error,"Nenhum save correspondente encontrado neste backup para o usuario escolhido.");ok=-1;}
    return ok;
}
static int restore_modes(const char *source,const char *dest,unsigned depth,int preserve) {
    struct stat st;if(depth>32||lstat(source,&st)||S_ISLNK(st.st_mode))return -1;
    mode_t mode=preserve&&(st.st_mode&0777)?st.st_mode&0777:S_ISDIR(st.st_mode)?0755:0644;
    if(chmod(dest,mode))return -1;
    if(!S_ISDIR(st.st_mode))return S_ISREG(st.st_mode)?0:-1;
    DIR *d=opendir(source);if(!d)return -1;struct dirent *e;int ok=0;
    while((e=readdir(d))){if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;char a[PATH_MAX],b[PATH_MAX];if(join(a,source,e->d_name)||join(b,dest,e->d_name)||restore_modes(a,b,depth+1,preserve)){ok=-1;break;}}
    closedir(d);return ok;
}
static int restore_game_files(const char *source,const char *dest) {
    /* Native destination keeps its own sce_sys, including user ownership. */
    int fd=open(dest,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return -1;
    DIR *d=fdopendir(fd);if(!d){close(fd);return -1;}
    struct stat st;if(fstat(fd,&st)){closedir(d);return -1;}
    struct dirent *e;int ok=0;
    while((e=readdir(d))) {
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")||!strcmp(e->d_name,"sce_sys"))continue;
        if(remove_snapshot_at(fd,e->d_name,st.st_dev,0)){ok=-1;break;}
    }
    closedir(d);if(ok)return -1;
    d=opendir(source);if(!d)return -1;
    unsigned copied=0;
    while((e=readdir(d))) {
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")||!strcmp(e->d_name,"sce_sys"))continue;
        char a[PATH_MAX],b[PATH_MAX];if(join(a,source,e->d_name)||join(b,dest,e->d_name)||tree(a,b,0)||restore_modes(a,b,0,1)){ok=-1;break;}
        ++copied;
    }
    closedir(d);return copied?ok:-1;
}
#ifndef BKP_WEB_TEST
static int sfo_string_is(const char *mount,const char *field,const char *value) {
    char path[PATH_MAX];if(join(path,mount,"sce_sys/param.sfo"))return 0;
    size_t size;unsigned char *p=metadata_read(path,&size);if(!p)return 0;int ok=0;
    if(size<20||memcmp(p,"\0PSF",4))goto done;
    uint32_t keys=meta_u32(p+8),data=meta_u32(p+12),n=meta_u32(p+16);
    if(n>(size-20)/16||keys<20+n*16||keys>=data||data>=size)goto done;
    for(uint32_t i=0;i<n;i++) {
        const unsigned char *e=p+20+i*16;uint32_t key=(uint32_t)e[0]|((uint32_t)e[1]<<8),len=meta_u32(e+4),off=meta_u32(e+12);
        if(key>=data-keys||!memchr(p+keys+key,0,data-keys-key)||strcmp((char *)p+keys+key,field))continue;
        size_t expected=strlen(value)+1;
        if(off>size-data||len>size-data-off||len<expected)break;
        if(!memcmp(p+data+off,value,expected))ok=1;
    }
done:free(p);return ok;
}
static int mount_image(const char *image,const char *key_file,int ps4,const char *where) {
    restore_trace("mount-read-key",image,ps4);
    uint8_t *buf=calloc(1,256);if(!buf)return -1;
    int fd=open(ps4?key_file:image,O_RDONLY|O_NOFOLLOW);
    int ok=fd>=0&&pread(fd,buf,96,ps4?0:0x800)==96;if(fd>=0)close(fd);
    if(!ok){free(buf);return -1;}
    int device=open("/dev/pfsmgr",O_RDWR);if(device<0){free(buf);return -1;}
    restore_trace("mount-unwrap-key",image,0);
    int result=ioctl(device,0xc0845302,buf);close(device);
    restore_trace("mount-key-result",image,result);
    if(result<0||mkdirs(where)){free(buf);return -1;}
    BkpMountOpt opt={0};sceFsInitMountSaveDataOpt(&opt);opt.budget="system";
    restore_trace("mount-call",where,0);
    result=sceFsMountSaveData(&opt,image,where,buf+96);
    restore_trace("mount-result",where,result);
    memset(buf,0,256);free(buf);return result;
}
static int unmount_image(const char *where) {
    BkpUnmountOpt opt={0};sceFsInitUmountSaveDataOpt(&opt);
    return sceFsUmountSaveData(&opt,where,0,0);
}
static int key_path(char path[PATH_MAX],const char *image) {
    const char *leaf=strrchr(image,'/');if(!leaf||strncmp(leaf+1,"sdimg_",6))return -1;
    size_t dir=(size_t)(leaf-image)+1;
    if(dir+strlen(leaf+7)+5>=PATH_MAX)return -1;
    memcpy(path,image,dir);snprintf(path+dir,PATH_MAX-dir,"%s.bin",leaf+7);return 0;
}
static int native_restore(const RestoreTask *t,const char *title,const char *work,unsigned long epoch,char error[256]) {
    restore_trace("native-enter",t->source,0);
    char incoming[PATH_MAX],target[PATH_MAX],old[PATH_MAX],a[PATH_MAX],b[PATH_MAX],source_key[PATH_MAX],target_key[PATH_MAX],candidate[PATH_MAX];
    if(join(incoming,work,"incoming.img")||join(target,work,"target.img")||join(old,work,"original.img")||join(a,work,"mount-source")||join(b,work,"mount-target"))return -1;
    struct stat before,after;if(lstat(t->destination,&before))return -1;
    restore_trace("copy-incoming",t->source,0);
    if(copyfile(t->source,incoming))return -1;
    restore_trace("copy-target",t->destination,0);
    if(copyfile(t->destination,target))return -1;
    restore_trace("preserve-target",old,0);
    if(copyfile(t->destination,old))return -1;
    if(t->ps4) {
        char saved_key[PATH_MAX];
        if(key_path(source_key,t->source)||key_path(target_key,t->destination)||join(saved_key,work,"original.bin")||copyfile(target_key,saved_key)) {strcpy(error,"Chave .bin PS4 ausente ou invalida. O save atual foi preservado.");return -1;}
    }
    restore_trace("credentials-read",title,0);
    restore_trace("credentials-posix-uid",title,(int)getuid());
    restore_trace("credentials-set",title,0);
    BkpPrivileges privileges;
    if(bkp_privileges_enter(&privileges)){restore_trace("credentials-failed",privileges.failure,privileges.failure_code);snprintf(error,256,"Nao foi possivel preparar privilegios: %s (retorno %d). Veja restore.log. O save atual foi preservado.",privileges.failure,privileges.failure_code);return -1;}
    restore_trace("credentials-ready",title,(int)kernel_get_ucred_uid(getpid()));
    int ma=mount_image(incoming,source_key,t->ps4,a),mb=-1,ok=-1,result=-1;
    if(ma<0){snprintf(error,256,"Nao foi possivel montar o backup criptografado (0x%08x, errno %d). O save atual nao foi substituido.",(unsigned)ma,errno);goto mounted_done;}
    mb=mount_image(target,target_key,t->ps4,b);
    const char *slot=strrchr(t->source,'/');slot=slot?slot+7:"";
    if(mb<0||!sfo_string_is(a,"TITLE_ID",title)||!sfo_string_is(b,"TITLE_ID",title)||!sfo_string_is(a,"SAVEDATA_DIRECTORY",slot)||!sfo_string_is(b,"SAVEDATA_DIRECTORY",slot)){strcpy(error,"O save local ou o backup nao corresponde ao jogo e slot selecionados.");goto mounted_done;}
    restore_trace("copy-game-files",title,0);
    if(!restore_idle(&epoch)||restore_game_files(a,b)){strcpy(error,"Falha ao preparar os dados restaurados. O save atual foi preservado.");goto mounted_done;}
    sync();ok=0;
mounted_done:
    restore_trace("unmount-images",title,ok);
    if(mb>=0&&unmount_image(b)<0){ok=-1;strcpy(error,"Falha ao desmontar a imagem temporaria de destino. Reinicie antes de tentar novamente. O save atual foi preservado.");}
    if(ma>=0&&unmount_image(a)<0){ok=-1;strcpy(error,"Falha ao desmontar a imagem temporaria do backup. Reinicie antes de tentar novamente. O save atual foi preservado.");}
    if(ok||!restore_idle(&epoch)||lstat(t->destination,&after)||!same_stat(&before,&after))goto privileges_done;
    if(snprintf(candidate,sizeof candidate,"%s.save-bkp-%ld",t->destination,(long)getpid())>=(int)sizeof candidate)goto privileges_done;
    restore_trace("prepare-commit",candidate,0);
    if(copyfile(target,candidate))goto privileges_done;
    if(chmod(candidate,before.st_mode&0777)||!restore_idle(&epoch)||rename(candidate,t->destination)){unlink(candidate);goto privileges_done;}
    sync();restore_trace("native-complete",t->destination,0);result=0;
privileges_done:;
    int restored=bkp_privileges_leave(&privileges);restore_trace("credentials-restored",title,restored);
    if(restored){strcpy(error,result?"Falha ao repor credenciais do payload. Recarregue o ELF antes de tentar novamente.":"Dados copiados, mas houve falha ao repor credenciais do payload. Recarregue o ELF e confira o jogo.");return -1;}
    return result;
}
#else
static int native_restore(const RestoreTask *t,const char *title,const char *work,unsigned long epoch,char error[256]) {
    (void)t;(void)title;(void)work;(void)epoch;
    strcpy(error,"Montagem nativa so pode ser validada no PS5.");return -1;
}
#endif
static int homebrew_restore(const RestoreTask *t,const char *work,unsigned long epoch) {
    char staged[PATH_MAX],previous[PATH_MAX],parent[PATH_MAX];
    if(snprintf(staged,sizeof staged,"%s.save-bkp-%ld",t->destination,(long)getpid())>=(int)sizeof staged||join(previous,work,"previous"))return -1;
    strcpy(parent,t->destination);char *slash=strrchr(parent,'/');if(!slash)return -1;*slash=0;
    if(mkdirs(parent)||!no_link_parents(t->destination)||tree(t->source,staged,0)||restore_modes(t->source,staged,0,0)||!restore_idle(&epoch))return -1;
    struct stat st;int exists=!lstat(t->destination,&st);
    if(exists&&rename(t->destination,previous))return -1;
    if(rename(staged,t->destination)){if(exists)rename(previous,t->destination);return -1;}
    sync();return 0;
}
static void restore_users(FILE *out) {
    char home[PATH_MAX];DIR *d=NULL;
    if(!console_path(home,"/user/home"))d=opendir(home);
    fputc('[',out);int first=1;
    if(d){struct dirent *e;while((e=readdir(d))){if(!uid_valid(e->d_name))continue;
        char user[PATH_MAX],path[PATH_MAX],name[65]={0};
        if(join(user,home,e->d_name)||!directory(user)||join(path,user,"username.dat"))continue;
        int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd>=0){ssize_t n=read(fd,name,64);if(n>0)name[n]=0;close(fd);}
        if(!name[0])snprintf(name,sizeof name,"Usuario %.8s",e->d_name);
        if(!first)fputc(',',out);
        first=0;fputs("{\"id\":",out);json_string(out,e->d_name);fputs(",\"name\":",out);json_string(out,name);fputc('}',out);
    }closedir(d);}fputc(']',out);
}
static void restore_info(FILE *out,const char *snapshot,const char *title) {
    fputs("{\"token\":",out);json_string(out,restore_token);fputs(",\"sources\":[",out);
    int fd=snapshot_manifest(snapshot),first=1,homebrew=0;FILE *m=fd<0?NULL:fdopen(fd,"r");char seen[64][9];unsigned count=0;
    if(m){char line[PATH_MAX+64];while(fgets(line,sizeof line,m)){char *leaf,*origin;if(!source_line(line,&leaf,&origin))continue;
        if(homebrew_allowed(title,origin)){homebrew=1;continue;}
        char uid[9],source[PATH_MAX],game[PATH_MAX];int ps4;
        if(!native_origin(origin,uid,&ps4)||join(source,snapshot,leaf)||join(game,source,title)||!directory(game))continue;
        int found=0;for(unsigned i=0;i<count;i++)if(!strcmp(uid,seen[i]))found=1;
        if(found||count==64)continue;
        strcpy(seen[count++],uid);if(!first)fputc(',',out);first=0;json_string(out,uid);
    }fclose(m);}else if(fd>=0)close(fd);
    if(homebrew){if(!first)fputc(',',out);json_string(out,"homebrew");}
    fputs("],\"users\":",out);restore_users(out);fputs(",\"freshSaveRequired\":true}",out);
}
static void restore_run(FILE *out,const char *snapshot,const char *title,const char *source,const char *target) {
    char error[256]="Falha ao restaurar. Consulte os arquivos de recuperacao; o backup no USB foi mantido.";
    unsigned completed=0,total=0;int ok=-1;
    int needs_local=0;char missing[256]={0};
    restore_trace("request",title,0);
    if(atomic_load(&reload_stopping)){fputs("{\"error\":\"Payload atualizando. Aguarde a nova instancia iniciar.\"}",out);return;}
    if(pthread_mutex_trylock(&operation_mutex)){fputs("{\"error\":\"Outra operacao esta em andamento.\"}",out);return;}
    unsigned long epoch=ULONG_MAX;RestoreTask *tasks=calloc(RESTORE_MAX,sizeof *tasks);
    restore_pause(1);
    if(!tasks)goto done;
    if(!restore_idle(&epoch)){strcpy(error,"Feche todos os jogos e aplicativos antes de restaurar.");goto done;}
    if(!restore_token[0]||!snapshot_complete(snapshot,title)||(!uid_valid(source)&&strcmp(source,"homebrew"))||(!uid_valid(target)&&strcmp(source,"homebrew")))goto done;
    if(restore_plan(snapshot,title,source,target,tasks,&total,error,&needs_local,missing))goto done;
    restore_trace("plan-ready",title,(int)total);
    char root[PATH_MAX],recovery[PATH_MAX],work[PATH_MAX];
    if(console_path(root,"/data/save-bkp/restore-recovery")||mkdirs(root))goto done;
    static unsigned serial;
    if(snprintf(recovery,sizeof recovery,"%s/%s-%lld-%u",root,title,(long long)time(NULL),++serial)>=(int)sizeof recovery||mkdir(recovery,0700))goto done;
    char plan_path[PATH_MAX];
    if(join(plan_path,recovery,"restore-plan.tsv"))goto done;
    FILE *plan=fopen(plan_path,"wx");if(!plan)goto done;
    for(unsigned i=0;i<total;i++)fprintf(plan,"item-%03u\t%s\t%s\n",i,tasks[i].source,tasks[i].destination);
    int plan_error=fflush(plan)||fsync(fileno(plan));if(fclose(plan))plan_error=1;if(plan_error)goto done;
#ifndef BKP_WEB_TEST
    pthread_mutex_lock(&ui_mutex);ui_restoring=1;strcpy(ui_title,title);ui_files=ui_bytes=0;pthread_mutex_unlock(&ui_mutex);
#endif
    for(unsigned i=0;i<total;i++) {
        restore_trace("item-start",tasks[i].source,(int)i);
        char leaf[32];snprintf(leaf,sizeof leaf,"item-%03u",i);
        if(join(work,recovery,leaf)||mkdir(work,0700)||!restore_idle(&epoch))goto done;
        if(tasks[i].native?native_restore(&tasks[i],title,work,epoch,error):homebrew_restore(&tasks[i],work,epoch))goto done;
        ++completed;
    }
    ok=0;
done:
    restore_trace(ok?"request-failed":"request-complete",ok?error:title,(int)completed);
#ifndef BKP_WEB_TEST
    pthread_mutex_lock(&ui_mutex);ui_restoring=0;pthread_mutex_unlock(&ui_mutex);
    char logfile[PATH_MAX];
    if(!console_path(logfile,"/data/save-bkp/events.log")){FILE *log=fopen(logfile,"a");if(log){fprintf(log,"%lld %s RESTORE_%s %u/%u\n",(long long)time(NULL),title,ok?"FAILED_OR_PARTIAL":"COPIED",completed,total);fclose(log);}}
#endif
    fprintf(out,"{\"ok\":%s,\"completed\":%u,\"total\":%u,\"usbPreserved\":true",ok?"false":"true",completed,total);
    if(ok){fputs(",\"error\":",out);json_string(out,error);}
    else fputs(",\"message\":\"Copia restaurada. Abra o jogo para validar o progresso. O backup no USB foi preservado.\"",out);
    if(needs_local){fputs(",\"code\":\"LOCAL_SAVE_REQUIRED\",\"missingFile\":",out);json_string(out,missing);}
    fputc('}',out);free(tasks);pthread_mutex_unlock(&operation_mutex);
}
