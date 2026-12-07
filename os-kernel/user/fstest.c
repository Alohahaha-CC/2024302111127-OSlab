#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"
static char a[1024],b[1024];
static void check(int ok,char *s){if(!ok){printf("fstest FAIL: %s\n",s);exit(1);}}
int main(void){
  unlink("ft");unlink("ftlink");
  int fd=open("ft",O_CREATE|O_RDWR);check(fd>=0,"create");
  for(int k=0;k<16;k++){for(int j=0;j<1024;j++)a[j]=(k+j)%251;check(write(fd,a,1024)==1024,"write indirect");}
  struct stat st;check(fstat(fd,&st)==0 && st.type==T_FILE && st.nlink==1 && st.size==16384,"stat");
  close(fd);check(link("ft","ftlink")==0,"link");fd=open("ftlink",O_RDWR);
  check(unlink("ft")==0 && unlink("ftlink")==0,"unlink open");
  check(fstat(fd,&st)==0 && st.nlink==0,"delayed reclaim");
  for(int k=0;k<16;k++){check(read(fd,b,1024)==1024,"read");for(int j=0;j<1024;j++)check((uchar)b[j]==(k+j)%251,"contents");}
  check(write(fd,"tail",4)==4,"write unlinked");close(fd);
  check(open("ft",O_RDONLY)<0,"gone");
  check(mkdir("ftdir")==0 && chdir("ftdir")==0 && mkdir("sub")==0,"mkdir chdir");
  fd=open("sub/data",O_CREATE|O_WRONLY);check(fd>=0,"nested");close(fd);
  check(unlink("sub")<0 && unlink(".")<0 && unlink("..")<0,"reject directories");
  check(unlink("sub/data")==0 && unlink("sub")==0 && chdir("/")==0 && unlink("ftdir")==0,"cleanup");
  printf("fstest PASS: metadata, links, delayed reclaim, indirect blocks, paths\n");exit(0);
}
