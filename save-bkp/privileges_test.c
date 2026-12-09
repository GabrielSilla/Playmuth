/* Test credential rollback using mocks. Never changes the host's credentials. */
#include <sys/types.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>
static uid_t uid_value=1000,ruid_value=1001,svuid_value=1002;
static uint64_t auth_value=0x4800000000000006ULL;
static uint8_t caps_value[16];
static int writes,fail_write;
static int fail(void){return ++writes==fail_write;}
static uid_t kernel_get_ucred_uid(pid_t p){(void)p;return uid_value;}
static uid_t kernel_get_ucred_ruid(pid_t p){(void)p;return ruid_value;}
static uid_t kernel_get_ucred_svuid(pid_t p){(void)p;return svuid_value;}
static uint64_t kernel_get_ucred_authid(pid_t p){(void)p;return auth_value;}
static int kernel_get_ucred_caps(pid_t p,uint8_t *c){(void)p;memcpy(c,caps_value,16);return 0;}
static int kernel_set_ucred_uid(pid_t p,uid_t u){(void)p;if(fail())return -1;uid_value=u;return 0;}
static int kernel_set_ucred_ruid(pid_t p,uid_t u){(void)p;if(fail())return -1;ruid_value=u;return 0;}
static int kernel_set_ucred_svuid(pid_t p,uid_t u){(void)p;if(fail())return -1;svuid_value=u;return 0;}
static int kernel_set_ucred_authid(pid_t p,uint64_t a){(void)p;if(fail())return -1;auth_value=a;return 0;}
static int kernel_set_ucred_caps(pid_t p,const uint8_t *c){(void)p;if(fail())return -1;memcpy(caps_value,c,16);return 0;}
#include "privileges.h"
static int original(void){uint8_t zero[16]={0};return uid_value==1000&&ruid_value==1001&&svuid_value==1002&&auth_value==0x4800000000000006ULL&&!memcmp(caps_value,zero,16);}
int main(void) {
    BkpPrivileges p;
    if(bkp_privileges_enter(&p)||uid_value||ruid_value||svuid_value)return 1;
    if(bkp_privileges_leave(&p)||!original())return 2;
    for(int point=1;point<=5;point++) {
        writes=0;fail_write=point;
        if(!bkp_privileges_enter(&p)||!original())return 3;
    }
    fail_write=0;writes=0;
    if(bkp_privileges_enter(&p)||bkp_privileges_leave(&p)||!original())return 4;
    puts("Credential tests passed: temporary root, normal rollback, rollback after each failed setup write.");return 0;
}
