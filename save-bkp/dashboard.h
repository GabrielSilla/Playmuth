/* Small read-only HTTP dashboard. No filesystem paths supplied by the browser. */
#include <sys/socket.h>
#include <netinet/in.h>
#include <signal.h>
#include <poll.h>
#include "dashboard_html.h"
#define DASHBOARD_PORT 9088
static void json_string(FILE *out,const char *s) {
    fputc('"',out);
    for(const unsigned char *p=(const void *)s;*p;p++) {
        if(*p=='"'||*p=='\\'){fputc('\\',out);fputc(*p,out);}
        else if(*p<32)fprintf(out,"\\u%04x",*p);
        else fputc(*p,out);
    }
    fputc('"',out);
}
static int snapshot_id(const char *s) {
    size_t n=strlen(s);if(n<12||n>120)return 0;
    if(strncmp(s,"PPSA",4)&&strncmp(s,"CUSA",4)&&strncmp(s,"FAKE",4))return 0;
    for(size_t i=0;i<n;i++)if(!((s[i]>='A'&&s[i]<='Z')||(s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='-'||s[i]=='.'))return 0;
    return !strstr(s,"..");
}
#include "title_names.h"
#include "restore.h"
static int query_value(const char *url,const char *key,char *out,size_t size) {
    const char *p=strchr(url,'?');int found=0;if(!p)return 0;
    for(++p;*p;) {
        const char *end=strchr(p,'&');if(!end)end=p+strlen(p);
        size_t k=strlen(key);
        if((size_t)(end-p)>k&&!strncmp(p,key,k)&&p[k]=='=') {
            size_t n=(size_t)(end-p)-k-1;if(found||n>=size)return 0;
            memcpy(out,p+k+1,n);out[n]=0;found=1;
        }
        p=*end?end+1:end;
    }
    return found;
}
static int header_equals(const char *request,const char *key,const char *value) {
    const char *p=strstr(request,"\r\n");if(!p)return 0;p+=2;
    while(*p&&strncmp(p,"\r\n",2)) {
        const char *end=strstr(p,"\r\n");if(!end)return 0;
        size_t k=strlen(key);
        if((size_t)(end-p)>k&&!strncasecmp(p,key,k)&&p[k]==':') {
            const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))v++;
            return (size_t)(end-v)==strlen(value)&&!memcmp(v,value,(size_t)(end-v));
        }
        p=end+2;
    }
    return 0;
}
static void dashboard_text(FILE *out,const char *dir,const char *name) {
    char path[PATH_MAX];
    if(join(path,dir,name)){json_string(out,"Arquivo indisponivel");return;}
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    struct stat st;
    if(fd<0){json_string(out,"Arquivo indisponivel (backup antigo ou em andamento)");return;}
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);json_string(out,"Arquivo indisponivel");return;}
    const size_t limit=1024*1024;
    char *buf=malloc(limit+128);if(!buf){close(fd);json_string(out,"Sem memoria");return;}
    size_t used=0;
    while(used<limit) {
        ssize_t n=read(fd,buf+used,limit-used);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)break;
        used+=(size_t)n;
    }
    close(fd);buf[used]=0;
    if(st.st_size>(off_t)limit)strcat(buf,"\n[Lista limitada a 1 MiB; consulte files.tsv completo no USB]");
    json_string(out,buf);free(buf);
}
static void dashboard_list(FILE *out) {
    char root[PATH_MAX];DIR *d=NULL;
    if(!dashboard_root(root))d=opendir(root);
    fputs("[",out);
    if(d){struct dirent *e;int first=1,shown=0;
        while((e=readdir(d))&&shown<1000) {
            char path[PATH_MAX];
            if(!snapshot_id(e->d_name)||join(path,root,e->d_name)||!directory(path))continue;
            if(!first)fputc(',',out);
            first=0;shown++;
            json_string(out,e->d_name);
        }
        closedir(d);
    }
    fputs("]",out);
}
static void dashboard_catalog(FILE *out) {
    char root[PATH_MAX];DIR *d=NULL;int first=1;unsigned scanned=0;
    if(!dashboard_root(root))d=opendir(root);
    fputc('[',out);
    if(d){struct dirent *e;
        while(scanned++<2000&&(e=readdir(d))) {
            char path[PATH_MAX],title[10];
            if(!snapshot_id(e->d_name)||e->d_name[9]!='-'||strstr(e->d_name,".partial")||join(path,root,e->d_name)||!directory(path))continue;
            memcpy(title,e->d_name,9);title[9]=0;
            if(!snapshot_complete(path,title))continue;
            char report[PATH_MAX],line[2048];unsigned long long files=0,bytes=0,stamp=0;
            sscanf(e->d_name+10,"%llu",&stamp);
            if(!join(report,path,"manifest.txt")) {
                int fd=open(report,O_RDONLY|O_NOFOLLOW);
                FILE *m=fd<0?NULL:fdopen(fd,"r");
                if(m){while(fgets(line,sizeof line,m)){sscanf(line,"FILES %llu",&files);sscanf(line,"BYTES %llu",&bytes);}fclose(m);}
                else if(fd>=0)close(fd);
            }
            if(!first)fputc(',',out);
            first=0;fputs("{\"id\":",out);json_string(out,e->d_name);
            fputs(",\"title\":",out);json_string(out,title);
            fprintf(out,",\"files\":%llu,\"bytes\":%llu,\"timestamp\":%llu}",files,bytes,stamp);
        }closedir(d);
    }
    fputc(']',out);
}
static void *dashboard_thread(void *unused) {
    (void)unused;
    /* All clients are served serially, with bounded requests and I/O timeout. */
    signal(SIGPIPE,SIG_IGN);
    unsigned char secret[16];arc4random_buf(secret,sizeof secret);
    for(unsigned i=0;i<sizeof secret;i++)snprintf(restore_token+i*2,3,"%02x",secret[i]);
    int server=socket(AF_INET,SOCK_STREAM,0),yes=1;
    if(server<0)return NULL;
    setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
    int port=DASHBOARD_PORT;
#ifdef BKP_WEB_TEST
    const char *test_port=getenv("BKP_TEST_PORT");if(test_port){int n=atoi(test_port);if(n>1024&&n<65536)port=n;}
#endif
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_port=htons(port);addr.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bind(server,(void *)&addr,sizeof addr)||listen(server,4)){
#ifndef BKP_WEB_TEST
        notify("nao foi possivel abrir o painel na porta 9088; backups continuam");
#endif
        close(server);return NULL;
    }
#ifndef BKP_WEB_TEST
    notify("painel: http://IP-DO-PS5:9088 (mesma rede)");
#endif
    while(!atomic_load(&reload_stopping)) {
        struct pollfd ready={server,POLLIN,0};
        if(poll(&ready,1,500)<=0)continue;
        if(atomic_load(&reload_stopping))break;
        int client=accept(server,NULL,NULL);if(client<0)continue;
        struct timeval timeout={3,0};
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
        setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout);
        char request[4096]={0};size_t used=0;
        while(used<sizeof request-1 && !strstr(request,"\r\n\r\n")) {
            ssize_t n=recv(client,request+used,sizeof request-1-used,0);
            if(n<=0)break;
            used+=(size_t)n;request[used]=0;
        }
        FILE *out=fdopen(client,"w");if(!out){close(client);continue;}
        char method[8],target[256],version[16];
        if(!strstr(request,"\r\n\r\n")||sscanf(request,"%7s %255s %15s",method,target,version)!=3||(strcmp(method,"GET")&&strcmp(method,"POST"))) {
            fputs("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n",out);fclose(out);continue;
        }
        int page=!strcmp(target,"/");
        int status=!strcmp(target,"/api/status"),list=!strcmp(target,"/api/backups"),names=!strcmp(target,"/api/titles");
        int catalog=!strcmp(target,"/api/catalog");
        int info=!strncmp(target,"/api/restore-info?",sizeof("/api/restore-info?")-1);
        int restore=!strncmp(target,"/api/restore?",sizeof("/api/restore?")-1);
        int pause=!strncmp(target,"/api/pause?",sizeof("/api/pause?")-1);
        const char *id=!strncmp(target,"/api/detail?id=",15)?target+15:NULL;
        char root[PATH_MAX],detail[PATH_MAX];
        int valid_detail=id&&snapshot_id(id)&&!dashboard_root(root)&&!join(detail,root,id)&&directory(detail);
        char restore_id[128]={0},source[16]={0},user[16]={0},restore_dir[PATH_MAX],title[10];
        int valid_restore=(info||restore)&&query_value(target,"id",restore_id,sizeof restore_id)&&snapshot_id(restore_id)&&!dashboard_root(root)&&!join(restore_dir,root,restore_id)&&directory(restore_dir);
        if(valid_restore){memcpy(title,restore_id,9);title[9]=0;valid_restore=snapshot_complete(restore_dir,title)&&!strstr(restore_id,".partial");}
        if(restore&&(!valid_restore||strcmp(method,"POST")||!restore_token[0]||!header_equals(request,"X-Save-BKP-Token",restore_token)||!query_value(target,"source",source,sizeof source)||!query_value(target,"target",user,sizeof user))) {
            fputs("HTTP/1.1 403 Forbidden\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"Pedido de restauracao invalido. Reabra o dialogo no painel.\"}",out);fclose(out);continue;
        }
        char pause_value[4]={0};
        if(pause&&(strcmp(method,"POST")||!restore_token[0]||!header_equals(request,"X-Save-BKP-Token",restore_token)||!query_value(target,"value",pause_value,sizeof pause_value)||(strcmp(pause_value,"0")&&strcmp(pause_value,"1")))){fputs("HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n",out);fclose(out);continue;}
        if(!restore&&!pause&&strcmp(method,"GET")){fputs("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n",out);fclose(out);continue;}
        if(!page&&!status&&!list&&!names&&!catalog&&!valid_detail&&!valid_restore&&!pause) {
            fputs("HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n",out);fclose(out);continue;
        }
        fprintf(out,"HTTP/1.1 200 OK\r\nContent-Type: %s; charset=utf-8\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; frame-ancestors 'none'\r\nConnection: close\r\n\r\n",page?"text/html":"application/json");
        if(page)fwrite(dashboard_html,1,sizeof dashboard_html,out);
        else if(status)dashboard_status(out);
        else if(list)dashboard_list(out);
        else if(names)dashboard_names(out);
        else if(catalog)dashboard_catalog(out);
        else if(info)restore_info(out,restore_dir,title);
        else if(restore)restore_run(out,restore_dir,title,source,user);
        else if(pause){restore_pause(!strcmp(pause_value,"1"));fputs("{\"ok\":true}",out);}
        else {
            fputs("{\"manifest\":",out);dashboard_text(out,detail,"manifest.txt");
            fputs(",\"files\":",out);dashboard_text(out,detail,"files.tsv");fputs("}",out);
        }
        fclose(out);
    }
    close(server);
    return NULL;
}
