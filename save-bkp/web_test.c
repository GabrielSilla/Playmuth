/* Run the same HTTP implementation against a temporary fixture on Linux. */
#define BKP_TEST
#define BKP_WEB_TEST
#define main copy_test_main
#include "main.c"
#undef main
static const char *fixture;
static pthread_mutex_t operation_mutex=PTHREAD_MUTEX_INITIALIZER;
static int test_paused;
static void restore_pause(int paused){test_paused=paused;}
static int restore_idle(unsigned long *epoch) {
    if(epoch)*epoch=0;
    char path[PATH_MAX];snprintf(path,sizeof path,"%s/busy",fixture);
    return access(path,F_OK)!=0;
}
static int dashboard_root(char root[PATH_MAX]) {
    if(strlen(fixture)>=PATH_MAX)return -1;
    strcpy(root,fixture);return 0;
}
static void dashboard_status(FILE *out) {
    fprintf(out,"{\"usb\":true,\"active\":0,\"pending\":0,\"paused\":%s,\"copying\":false,\"title\":\"\",\"files\":1,\"bytes\":42}",test_paused?"true":"false");
}
#include "dashboard.h"
int main(int argc,char **argv) {
    if(argc==4&&!strcmp(argv[1],"--game-files"))return restore_game_files(argv[2],argv[3])?1:0;
    if(argc!=2)return 1;
    fixture=argv[1];dashboard_thread(NULL);return 0;
}
