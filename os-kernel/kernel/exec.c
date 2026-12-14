#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "proc.h"
#include "defs.h"
#include "file.h"
#include "elf.h"
#include "course_sid.h"

int kexec(char *path,char **argv) {
  struct proc *p=myproc(); struct inode *ip=0;
  pagetable_t pt=0; uint64 sz=0,sp,base,ustack[MAXARG+1];
  struct elfhdr elf; struct proghdr ph; int argc=0;
  char clean[MAXPATH]; int len=strlen(path);
  if(len>=MAXPATH)return -1;
  while(len && (path[len-1]=='\n' || path[len-1]=='\r' || path[len-1]==' ' || path[len-1]=='\t'))len--;
  memmove(clean,path,len);clean[len]=0;path=clean;
  begin_op();
  
  if(!(ip=namei(path))) {end_op();return -1;}
  ilock(ip);
  if(readi(ip,0,(uint64)&elf,0,sizeof(elf))!=sizeof(elf) || elf.magic!=ELF_MAGIC ||
     elf.phentsize!=sizeof(ph) || elf.phoff>ip->size ||
     (uint64)elf.phnum*sizeof(ph)>ip->size-elf.phoff) goto bad;
  if(!(pt=proc_pagetable(p))) goto bad;
  // 先在新页表里完成装载，失败时旧程序仍能继续运行。
  for(int i=0;i<elf.phnum;i++) {
    if(readi(ip,0,(uint64)&ph,elf.phoff+i*sizeof(ph),sizeof(ph))!=sizeof(ph)) goto bad;
    if(ph.type!=ELF_PROG_LOAD) continue;
    if(ph.memsz<ph.filesz || ph.vaddr+ph.memsz<ph.vaddr || ph.vaddr%PGSIZE ||
       ph.vaddr<sz || ph.vaddr+ph.memsz>=TRAPFRAME || ph.off>ip->size || ph.filesz>ip->size-ph.off) goto bad;
    // uvmalloc 自带 R、U；这里按 ELF 段标志补上执行或写权限。
    int perm=((ph.flags&1)?PTE_X:0)|((ph.flags&2)?PTE_W:0);
    uint64 newsz=uvmalloc(pt,sz,ph.vaddr+ph.memsz,perm);
    if(!newsz) goto bad;
    sz=newsz;
    for(uint64 j=0;j<ph.filesz;j+=PGSIZE) {
      uint64 pa=walkaddr(pt,ph.vaddr+j),n=ph.filesz-j;
      if(n>PGSIZE)n=PGSIZE;
      if(!pa || readi(ip,0,pa,ph.off+j,n)!=n)goto bad;
    }
  }
  if(uvm_check_range(pt,elf.entry,1,PTE_X)<0)goto bad;
  iunlockput(ip);end_op();ip=0;
  // 保护页有映射但没有 U 权限，用户栈向下越界会触发异常。
  sz=PGROUNDUP(sz); base=sz+LAB3_GUARD_PAGES*PGSIZE;
  uint64 newsz=uvmalloc(pt,sz,base+PGSIZE,PTE_W);
  if(!newsz)goto bad;
  for(uint64 a=sz;a<base;a+=PGSIZE)uvmclear(pt,a);
  sz=newsz;sp=sz;
  for(;argv[argc];argc++) {
    if(argc>=MAXARG)goto bad;
    uint64 n=strlen(argv[argc])+1;
    if(n>sp-base)goto bad;
    // 栈向低地址增长，每放一个参数都保持 16 字节对齐。
    sp=(sp-n)&~15ULL;
    if(sp<base || copyout(pt,sz,sp,argv[argc],n)<0)goto bad;
    ustack[argc]=sp;
  }
  ustack[argc]=0;sp=(sp-(argc+1)*8)&~15ULL;
  if(sp<base || copyout(pt,sz,sp,(char *)ustack,(argc+1)*8)<0)goto bad;
  // 段、栈和参数都准备成功后才切换页表，再释放旧地址空间。
  pagetable_t old=p->pagetable;uint64 oldsz=p->sz;
  p->pagetable=pt;p->sz=sz;
  char *name=path;for(char *q=path;*q;q++)if(*q=='/')name=q+1;
  safestrcpy(p->name,name,sizeof(p->name));
  p->tickets=default_tickets(p->name);p->stride=STRIDE_BIG/p->tickets;
  p->trapframe->epc=elf.entry;p->trapframe->sp=sp;p->trapframe->a1=sp;
  proc_freepagetable(old,oldsz);return argc;
bad:
  // 新页表和 inode 分别回收；ip 已置零说明读文件的事务已经结束。
  if(pt)proc_freepagetable(pt,sz);
  if(ip){iunlockput(ip);end_op();}
  return -1;
}
