#include "kernel/types.h"
#include "kernel/course_sid.h"
#include "user/user.h"

static void __attribute__((section(".text.helpers"))) check(int ok, char *what) {
  if (!ok) { printf("cowtest FAIL: %s\n",what); exit(1); }
}
static void __attribute__((section(".text.helpers"))) reap(void) {
  int st=123;
  check(wait(&st)>0 && st==0,"child status");
}
int main(int argc, char **argv) {
  if(argc==3 && !strcmp(argv[1],"argv-check")) {
    check(!strcmp(argv[2],"hello") && !argv[3] && !((uint64)argv&15),"argv layout");
    exit(0);
  }
  volatile char *p=(volatile char *)sbrk(4096);
  check(p!=(void *)-1,"sbrk");
  for(int r=0;r<12;r++) {
    p[0]=17;
    int pid=fork(); check(pid>=0,"fork alternating");
    if(!pid) { p[0]=34; pause(1); check(p[0]==34,"child isolation"); exit(0); }
    p[0]=51; reap(); check(p[0]==51,"parent isolation");
  }
  printf("cowtest PASS: alternating writes\n");
  for(int i=0;i<6;i++) {
    int pid=fork(); check(pid>=0,"fork many");
    if(!pid) { p[0]=(char)(60+i); pause(2); check(p[0]==60+i,"many isolation"); exit(0); }
  }
  for(int i=0;i<6;i++) reap();
  // Shell exec discarded its old mappings; all children have been reaped.
  check(pmc(1)==0,"shared pages returned to zero");
  printf("cowtest PASS: multiple children, shared=0\n");
  int pid=fork(); check(pid>=0,"fork readonly");
  if(!pid) { *(volatile char *)0=7; exit(2); }
  int st=0; check(wait(&st)>0 && st==-1,"readonly write killed");
  printf("cowtest PASS: readonly write killed, kernel alive\n");
  pid=fork(); check(pid>=0,"fork argv");
  if(!pid) { char *av[]={"cowtest","argv-check","hello",0}; exec("cowtest",av); exit(1); }
  reap();
  check(exec("hi",(char **)(uint64)-1)==-1,"invalid argv array");
  char *bad[]={ (char *)(uint64)-1, 0 };
  check(exec("hi",bad)==-1,"invalid argv string");
  char *many[34]; for(int i=0;i<33;i++) many[i]="x"; many[33]=0;
  check(exec("hi",many)==-1,"too many args");
  check(pmc(99)==(uint64)-1,"invalid pmc");
  printf("cowtest PASS: argv and invalid pointers\n");
  // Child writes more than its entire per-process budget while parent waits.
  int pages=LAB5_COW_BUDGET+4;
  volatile char *large=(volatile char *)sbrk(pages*4096);
  check(large!=(void *)-1,"budget allocation");
  for(int i=0;i<pages;i++) large[i*4096]=19;
  pid=fork(); check(pid>=0,"fork budget");
  if(!pid) {
    for(int i=0;i<pages;i++) large[i*4096]=38;
    for(int i=0;i<pages;i++) check(large[i*4096]==38,"budget child data");
    exit(0);
  }
  reap();
  for(int i=0;i<pages;i++) check(large[i*4096]==19,"budget parent data");
  check(pmc(1)==0,"budget shared cleanup");
  check(sbrk(-pages*4096)!=(void *)-1,"shrink budget");
  check(sbrk(-4096)!=(void *)-1,"shrink page");
  printf("cowtest PASS: budget downgrade continues\n");
  printf("cowtest PASS: all checks\n");
  exit(0);
}
