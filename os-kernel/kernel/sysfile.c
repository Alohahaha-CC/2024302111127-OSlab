// lab2 sysfile.c —— 控制台读写 + exec 系统调用(无文件系统)。
//
// lab2 只有标准输入(0)/输出(1、2), 直接对接 console; 磁盘/文件是 lab6 的债。

#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

uint64
sys_read(void)
{
  int fd, n;
  uint64 p;

  argint(0, &fd);
  argaddr(1, &p);
  argint(2, &n);

  if (fd != 0)
    return -1; // lab2 仅支持 stdin

  if (n < 0 || uvm_check_range(myproc()->pagetable,p,n,PTE_W)<0) return -1;
  return consoleread(1, p, n);
}

//2。取参数
uint64
sys_write(void)
{
  int fd, n;
  uint64 p;

  argint(0, &fd);
  argaddr(1, &p);
  argint(2, &n);

  if (fd != 1 && fd != 2)
    return -1; // lab2 仅支持 stdout/stderr

  return consolewrite(1, p, n);
}

uint64
sys_exec(void) {
  char path[MAXPATH], *argv[MAXARG+1];
  uint64 uargv, uarg;
  struct proc *p=myproc();
  argaddr(1,&uargv);
  if(argstr(0,path,MAXPATH)<0) return -1;
  char *buf=kalloc();
  if(!buf) return -1;
  uint64 used=0;
  int result=-1;
  for(int argc=0; argc<=MAXARG; argc++) {
    if (uargv > MAXVA - (argc+1)*sizeof(uint64) ||
        copyin(p->pagetable,p->sz,(char *)&uarg,uargv+argc*sizeof(uint64),sizeof(uarg))<0) break;
    argv[argc]=0;
    if(!uarg) { result=kexec(path,argv); break; }
    if(argc==MAXARG || used>=PGSIZE ||
       copyinstr(p->pagetable,p->sz,buf+used,uarg,PGSIZE-used)<0) break;
    argv[argc]=buf+used;
    used+=strlen(argv[argc])+1;
  }
  kfree(buf);
  return result;
}
