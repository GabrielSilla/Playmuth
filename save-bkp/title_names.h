/* Metadata is opened read-only. Lookup never writes into an installed title. */
static unsigned char *metadata_read(const char *path,size_t *size) {
    int fd=open(path,O_RDONLY|O_NOFOLLOW);struct stat st;
    if(fd<0)return NULL;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<1||st.st_size>1024*1024){close(fd);return NULL;}
    unsigned char *data=malloc((size_t)st.st_size+1);if(!data){close(fd);return NULL;}
    *size=0;
    while(*size<(size_t)st.st_size){ssize_t n=read(fd,data+*size,(size_t)st.st_size-*size);if(n<0&&errno==EINTR)continue;if(n<=0){free(data);close(fd);return NULL;}*size+=(size_t)n;}
    data[*size]=0;close(fd);return data;
}
static uint32_t meta_u32(const unsigned char *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static int sfo_name(const char *path,char name[256]) {
    size_t size;unsigned char *p=metadata_read(path,&size);int ok=0;
    if(!p)return 0;
    if(size<20||memcmp(p,"\0PSF",4))goto done;
    uint32_t keys=meta_u32(p+8),data=meta_u32(p+12),count=meta_u32(p+16);
    if(count>(size-20)/16||keys>=size||data>=size||keys<20+count*16||data<keys)goto done;
    for(uint32_t i=0;i<count;i++) {
        const unsigned char *e=p+20+i*16;
        uint32_t key=(uint32_t)e[0]|((uint32_t)e[1]<<8),len=meta_u32(e+4),offset=meta_u32(e+12);
        if(key>=data-keys||!memchr(p+keys+key,0,data-keys-key))continue;
        if(strcmp((char *)p+keys+key,"TITLE")||e[2]!=4||e[3]!=2||!len||len>256||offset>size-data||len>size-data-offset)continue;
        const unsigned char *value=p+data+offset;
        const unsigned char *end=memchr(value,0,len);if(!end||end==value)continue;
        memcpy(name,value,(size_t)(end-value));name[end-value]=0;ok=1;break;
    }
done:free(p);return ok;
}
static int hex4(const unsigned char *p,unsigned *code) {
    *code=0;
    for(int i=0;i<4;i++){unsigned c=p[i],n;if(c>='0'&&c<='9')n=c-'0';else if(c>='a'&&c<='f')n=c-'a'+10;else if(c>='A'&&c<='F')n=c-'A'+10;else return 0;*code=(*code<<4)|n;}return 1;
}
/* Decode a JSON string, including escaped Unicode and surrogate pairs. */
static const unsigned char *meta_string(const unsigned char *p,const unsigned char *end,char out[256]) {
    if(p==end||*p++!='"')return NULL;
    size_t used=0;
    while(p<end&&*p!='"') {
        unsigned code=*p++;
        if(code<32)return NULL;
        if(code=='\\') {
            if(p==end)return NULL;
            code=*p++;
            if(code=='u') {
                if(end-p<4||!hex4(p,&code))return NULL;
                p+=4;
                if(code>=0xd800&&code<=0xdbff){unsigned low;if(end-p<6||p[0]!='\\'||p[1]!='u'||!hex4(p+2,&low)||low<0xdc00||low>0xdfff)return NULL;p+=6;code=0x10000+((code-0xd800)<<10)+low-0xdc00;}
                else if(code>=0xdc00&&code<=0xdfff)return NULL;
                if(code<32)return NULL;
                unsigned char bytes[4];int n;
                if(code<128){bytes[0]=code;n=1;}else if(code<2048){bytes[0]=0xc0|(code>>6);bytes[1]=0x80|(code&63);n=2;}else if(code<65536){bytes[0]=0xe0|(code>>12);bytes[1]=0x80|((code>>6)&63);bytes[2]=0x80|(code&63);n=3;}else{bytes[0]=0xf0|(code>>18);bytes[1]=0x80|((code>>12)&63);bytes[2]=0x80|((code>>6)&63);bytes[3]=0x80|(code&63);n=4;}
                if(used+(size_t)n>255)return NULL;
                memcpy(out+used,bytes,(size_t)n);used+=(size_t)n;continue;
            }
            if(code!='"'&&code!='\\'&&code!='/')return NULL;
        }
        if(used==255)return NULL;
        out[used++]=(char)code;
    }
    if(p==end)return NULL;
    out[used]=0;return p+1;
}
static int param_name(const char *path,char name[256]) {
    size_t size;unsigned char *data=metadata_read(path,&size);if(!data)return 0;
    const unsigned char *p=data,*end=data+size;int ok=0;char key[256];
    while(p<end) {
        if(*p!='"'){p++;continue;}
        const unsigned char *next=meta_string(p,end,key);
        if(!next){p++;continue;}p=next;
        if(strcmp(key,"titleName"))continue;
        while(p<end&&(*p==' '||*p=='\r'||*p=='\n'||*p=='\t'))p++;
        if(p==end||*p++!=':')continue;
        while(p<end&&(*p==' '||*p=='\r'||*p=='\n'||*p=='\t'))p++;
        if(meta_string(p,end,name)&&name[0]){ok=1;break;}
    }
    free(data);return ok;
}
static int metadata_installed(const char *title,char name[256]) {
#ifdef BKP_WEB_TEST
    char path[PATH_MAX];
    if(snprintf(path,sizeof path,"%s/%s.param.json",fixture,title)>=(int)sizeof path)return 0;
    return param_name(path,name);
#else
    const char *formats[]={"/user/appmeta/%s/param.json","/system_data/priv/appmeta/%s/param.json","/data/homebrew/%s/sce_sys/param.json","/system_ex/app/%s/sce_sys/param.json"};
    for(unsigned i=0;i<sizeof formats/sizeof *formats;i++){char path[PATH_MAX];snprintf(path,sizeof path,formats[i],title);if(param_name(path,name))return 1;}
    return 0;
#endif
}
static int sfo_directory(const char *path,char name[256],unsigned depth,unsigned *budget) {
    if(depth>3||!*budget||!directory(path))return 0;
    DIR *d=opendir(path);if(!d)return 0;
    struct dirent *e;int ok=0;
    while(*budget&&(e=readdir(d))) {
        --*budget;if(e->d_name[0]=='.')continue;
        char child[PATH_MAX];if(join(child,path,e->d_name))continue;
        size_t n=strlen(e->d_name);
        if(n>4&&!strcmp(e->d_name+n-4,".sfo")){if(sfo_name(child,name)){ok=1;break;}}
        else if(directory(child)&&sfo_directory(child,name,depth+1,budget)){ok=1;break;}
    }
    closedir(d);return ok;
}
static int metadata_snapshot(const char *snapshot,const char *title,char name[256]) {
    DIR *d=opendir(snapshot);if(!d)return 0;
    struct dirent *e;unsigned budget=2048;int ok=0;
    while(budget&&(e=readdir(d))) {
        if(strncmp(e->d_name,"source-",7))continue;
        char source[PATH_MAX],path[PATH_MAX],relative[64];
        if(join(source,snapshot,e->d_name)||!directory(source))continue;
        snprintf(relative,sizeof relative,"user/%s",title);
        if(!join(path,source,relative)&&sfo_directory(path,name,0,&budget)){ok=1;break;}
        if(!join(path,source,title)&&sfo_directory(path,name,0,&budget)){ok=1;break;}
    }
    closedir(d);return ok;
}
static void dashboard_names(FILE *out) {
    char root[PATH_MAX];DIR *d=NULL;char seen[256][10];unsigned count=0;
    if(!dashboard_root(root))d=opendir(root);
    fputc('{',out);
    if(d){struct dirent *e;int first=1;unsigned scanned=0;
        while(count<256&&scanned++<2000&&(e=readdir(d))) {
            if(!snapshot_id(e->d_name)||e->d_name[9]!='-')continue;
            char title[10],name[256],path[PATH_MAX];memcpy(title,e->d_name,9);title[9]=0;
            int duplicate=0;for(unsigned i=0;i<count;i++)if(!strcmp(seen[i],title))duplicate=1;
            if(duplicate||join(path,root,e->d_name)||!directory(path))continue;
            if(!metadata_installed(title,name)&&!metadata_snapshot(path,title,name))continue;
            strcpy(seen[count++],title);
            if(!first)fputc(',',out);
            first=0;json_string(out,title);fputc(':',out);json_string(out,name);
        }closedir(d);
    }
    fputc('}',out);
}
