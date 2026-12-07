// lab3 vm.c —— SV39 三级页表 + 位图物理页分配器 + 受控拷贝 + 页表观测。
//
// 相比 lab2 的三处升级:
//   1. 物理页分配器: 由 bump(只增不回收) 换成**位图**, 每物理页 1 bit;
//      O(1) 释放, 分配按 LAB3_ALLOC_ORDER(本学号=2 中点) 检索空闲位;
//      可用上限受 LAB3_MEMCAP_DELTA 配额约束(空闲页 ≤ DELTA 时返回 0)。
//   2. mappages 失败回滚: 拆除本调用已建立的部分映射并回收空中间页表。
//   3. dump_pagetable: 按 dump_pagetable-ABI.md 输出页表结构。
//
// 回滚不变式(设计笔记 §"mappages 回滚一致性" 的落点):
//   - mappages 只拥有**本次调用中新建的中间页表页**; 失败时拆除 [va,a) 的
//     叶子映射(do_free=0, **不**释放调用方传入的物理页), 再回收空中间页表。
//   - 调用方传入的叶子物理页释放职责归**调用方**(uvmalloc/loadseg 各自
//     kfree 当前页 + uvmunmap(do_free=1) 已建页)。
//
// 分配器数据结构选型(设计笔记 §"阶段一" 的落点):
//   位图 vs 有序链表 —— 链表释放需按地址插入 O(n), memcap 批量释放数万页
//   退化为 O(n^2)(QEMU 下数分钟); 位图释放 O(1), 分配扫描空闲位, 元数据
//   开销 128MB 仅 ~4KB(1 页), 故选位图。

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "course_sid.h"

pagetable_t kernel_pagetable;

extern char etext[];      // kernel.ld 导出: 内核代码结束
extern char end[];        // kernel.ld 导出: 内核镜像结束(空闲页起点)
extern char trampoline[]; // trampoline.S

// ---------------------------------------------------------------------------
// 物理页分配器(位图 + 中点分配 + 配额)
// ---------------------------------------------------------------------------

static void reclaim_empty(pagetable_t root);

void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  if (mappages(kpgtbl, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t)kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // UART0 寄存器(必需)
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);
  kvmmap(kpgtbl, 0x100000, 0x100000, PGSIZE, PTE_R | PTE_W);
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // PLIC(必需, 一并覆盖到 0x10000000)
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // 内核代码段: 只读可执行(kernel.ld 已导出 etext, 故可细分权限)
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext - KERNBASE, PTE_R | PTE_X);

  // 内核数据 + 全部可用物理内存(空闲页/页表页都在这)恒等映射至 PHYSTOP
  kvmmap(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP - (uint64)etext,
         PTE_R | PTE_W);

  // trampoline 映射到最高虚拟地址(用户/内核同一 VA)
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // 每个进程槽位的内核栈(高地址 KSTACK)
  proc_mapstacks(kpgtbl);

  return kpgtbl;
}


//2.建内核页表，把内核镜像 + 全部物理内存恒等映射（地址照抄）
void
kvminit(void)
{
  kernel_pagetable = kvmmake();//建内核页表
}

void
kvminithart(void)
{
  sfence_vma();
  w_satp(MAKE_SATP(kernel_pagetable));//打开分页，satp告诉 CPU 当前该使用哪一套页表来进行虚拟地址到物理地址的转换。
  sfence_vma();
}

// ---------------------------------------------------------------------------
// 三级页表基元
// ---------------------------------------------------------------------------

// 1/返回 va 对应的 PTE 地址; alloc!=0 时按需创建中间页表页。
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if (va >= MAXVA)
    panic("walk");

  for (int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];//取这一级的索引
    if (*pte & PTE_V) {
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      if (!alloc || (pagetable = (pagetable_t)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;//建一张新页表
    }
  }
  return &pagetable[PX(0, va)];
}

// 3/根据页表和虚拟地址，查找对应的物理地址。
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if (va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if (pte == 0)
    return 0;
  if ((*pte & PTE_V) == 0)
    return 0;
  if ((*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  return pa;
}

// 2/为 [va, va+size) 建立到 [pa, pa+size) 的映射(需页对齐)。虚拟地址和物理地址绑定。
// 中途失败: 回滚已建立的部分映射(不释放调用方物理页)并回收中间页表。
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("mappages: va not aligned");
  if ((size % PGSIZE) != 0)
    panic("mappages: size not aligned");
  if (size == 0)
    panic("mappages: size");

  a = va;
  last = va + size - PGSIZE;
  for (;;) {
    if ((pte = walk(pagetable, a, 1)) == 0) {
      // 回滚: 拆除本调用已建的 [va, a) 叶子映射(物理页归调用方), 再回收空中间页表。
      uvmunmap(pagetable, va, (a - va) / PGSIZE, 0);
      reclaim_empty(pagetable);
      return -1;
    }
    if (*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;//写入这一条映射
    if (a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// 用户地址空间
// ---------------------------------------------------------------------------

pagetable_t
uvmcreate(void)
{
  pagetable_t pagetable;
  pagetable = (pagetable_t)kalloc();
  if (pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  for (a = va; a < va + npages * PGSIZE; a += PGSIZE) {
    if ((pte = walk(pagetable, a, 0)) == 0)
      continue;
    if ((*pte & PTE_V) == 0)
      continue;
    if (do_free) {
      uint64 pa = PTE2PA(*pte);
      kfree((void *)pa);
    }
    *pte = 0;
  }
}

uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  char *mem;
  uint64 a;

  if (newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  for (a = oldsz; a < newsz; a += PGSIZE) {
    mem = kalloc();
    if (mem == 0) {
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);
    if (mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_R | PTE_U | xperm) !=
        0) {
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }
  return newsz;
}

uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if (newsz >= oldsz)
    return oldsz;

  if (PGROUNDUP(newsz) < PGROUNDUP(oldsz)) {
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
    reclaim_empty(pagetable);
  }

  return newsz;
}

// 递归释放页表页(叶子映射须已清空)。
void
freewalk(pagetable_t pagetable)
{
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if ((pte & PTE_V) && (pte & (PTE_R | PTE_W | PTE_X)) == 0) {
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if (pte & PTE_V) {
      panic("freewalk: leaf");
    }
  }
  kfree((void *)pagetable);
}

static void
reclaim_empty(pagetable_t root)
{
  for (int i = 0; i < 512; i++) {
    pte_t pte = root[i];
    if (!(pte & PTE_V))
      continue;
    if ((pte & (PTE_R | PTE_W | PTE_X)) == 0) {
      pagetable_t child = (pagetable_t)PTE2PA(pte);
      reclaim_empty(child);
      int empty = 1;
      for (int j = 0; j < 512; j++)
        if (child[j] & PTE_V) {
          empty = 0;
          break;
        }
      if (empty) {
        root[i] = 0;
        kfree((void *)child);
      }
    }
  }
}

void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if (sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz) / PGSIZE, 1);
  freewalk(pagetable);
}

//把父进程的用户内存复制到孩子的地址空间。
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  pte_t *pte;
  uint64 pa, i;
  uint flags;
  for (i = 0; i < sz; i += PGSIZE) {
    // guard page 等未映射空洞: 跳过(s)。
    if ((pte = walk(old, i, 0)) == 0)
      continue;
    if ((*pte & PTE_V) == 0)
      continue;
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);
    if (flags & PTE_W) flags = (flags & ~PTE_W) | PTE_COW;
    if (mappages(new, i, PGSIZE, pa, flags) != 0) goto err;
    kref_inc(pa);
    *pte = PA2PTE(pa) | flags;
  }
  sfence_vma();
  return 0;

err:
  sfence_vma();
  uvmunmap(new, 0, i / PGSIZE, 1);
  return -1;
}

void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;

  pte = walk(pagetable, va, 0);
  if (pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// ---------------------------------------------------------------------------
// 受控拷贝(逐页校验地址合法性与 PTE_U 权限)
// ---------------------------------------------------------------------------

int
copyout(pagetable_t pagetable, uint64 psz, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  (void)psz;

  while (len > 0) {
    va0 = PGROUNDDOWN(dstva);
    if (va0 >= MAXVA)
      return -1;
    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0)
      return -1;
    pte = walk(pagetable, va0, 0);
    if ((*pte & PTE_W) == 0) {
      if (cow_alloc(pagetable, va0) < 0) return -1;
      pa0 = walkaddr(pagetable, va0);
    }
    n = PGSIZE - (dstva - va0);
    if (n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

int
copyin(pagetable_t pagetable, uint64 psz, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;

  (void)psz;

  while (len > 0) {
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if (n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

int
copyinstr(pagetable_t pagetable, uint64 psz, char *dst, uint64 srcva,
          uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  (void)psz;

  while (got_null == 0 && max > 0) {
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if (n > max)
      n = max;

    char *p = (char *)(pa0 + (srcva - va0));
    while (n > 0) {
      if (*p == '\0') {
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if (got_null)
    return 0;
  return -1;
}

// ---------------------------------------------------------------------------
// 页表观测(dump_pagetable-ABI.md)
// ---------------------------------------------------------------------------

static void
dump_level(pagetable_t pt, int level, uint64 va_base)
{
  for (int i = 0; i < 512; i++) {
    pte_t pte = pt[i];
    if (!(pte & PTE_V))
      continue;

    uint64 va = va_base | ((uint64)i << (PGSHIFT + 9 * level));
    uint64 pa = PTE2PA(pte);

    if (level > 0 && (pte & (PTE_R | PTE_W | PTE_X)) == 0) {
      // 非叶表项: 指向下一级页表
      printf("L%d va=0x%lx pa=0x%lx perm=----\n", level, va, pa);
      dump_level((pagetable_t)pa, level - 1, va);
    } else {
      // 叶子表项
      char p[5];
      p[0] = (pte & PTE_R) ? 'r' : '-';
      p[1] = (pte & PTE_W) ? 'w' : '-';
      p[2] = (pte & PTE_X) ? 'x' : '-';
      p[3] = (pte & PTE_U) ? 'u' : '-';
      p[4] = 0;
      printf("LEAF va=0x%lx pa=0x%lx perm=%s\n", va, pa, p);
    }
  }
}

// 打印指定进程页表结构(与 lab0 地址空间快照图对齐)。进程无关, 可现场重放。
void
dump_pagetable(pagetable_t pagetable)
{
  printf("DUMP-PAGETABLE begin\n");
  dump_level(pagetable, 2, 0);
  printf("DUMP-PAGETABLE end\n");
}

// Serializes the refcount observation and separation across CPUs.
// Static zero initialization is valid for an unlocked spinlock.
static struct spinlock cow_lock;
int cow_alloc(pagetable_t pt, uint64 va) {
  if (va >= MAXVA) return -1;
  acquire(&cow_lock);
  pte_t *pte=walk(pt, PGROUNDDOWN(va), 0);

  //检查地址范围、页表项是否存在、映射是否有效，以及是否允许用户访问。对于不可写页面，还必须检查 COW 标记。这样才能区分正常的写时复制与非法写入
  if (!pte || !(*pte & PTE_V) || !(*pte & PTE_U)) goto badcow;
  if (*pte & PTE_W) { release(&cow_lock); return 0; }
  if (!(*pte & PTE_COW)) goto badcow;

  uint64 pa=PTE2PA(*pte);
  uint64 flags=(PTE_FLAGS(*pte) & ~(PTE_COW | PTE_RSW1)) | PTE_W;
  //分两种情况：引用计数等于1和大于一
  //引用计数等于 1，说明这页已经只剩当前进程使用，直接恢复写权限、清除 COW 标记，不分配新页，也不复制。
  //引用计数大于 1，说明还有其他进程共享。先分配一个新物理页，复制旧页的全部内容，再把当前进程的 PTE 改为指向新页并允许写入，最后减少旧页的引用计数。
  if (kref_get(pa)==1) *pte=PA2PTE(pa)|flags;
  else {
    char *mem=kalloc();
    if (!mem) goto badcow;
    memmove(mem,(void *)pa,PGSIZE);
    *pte=PA2PTE(mem)|flags;
    kcow_record();
    kfree((void *)pa);
    struct proc *p=myproc();
    if (p && ++p->cow_copies == LAB5_COW_BUDGET)
      printf("[cow] pid=%d reached LAB5_COW_BUDGET=%d, downgrade: continue copying\n",p->pid,LAB5_COW_BUDGET);
  }
  sfence_vma(); release(&cow_lock); return 0;
badcow:
  release(&cow_lock); return -1;
}

int uvm_check_range(pagetable_t pt, uint64 va, uint64 len, int perm) {
  if (va >= MAXVA || len > MAXVA-va) return -1;
  for (uint64 n=0; n<len;) {
    pte_t *pte=walk(pt,va,0);
    if (!pte || !(*pte&PTE_V) || !(*pte&PTE_U)) return -1;
    if ((perm&PTE_W) && !(*pte&PTE_W) && cow_alloc(pt,va)<0) return -1;
    if ((*pte & perm) != (uint64)perm) return -1;
    uint64 step=PGSIZE-(va%PGSIZE);
    if(step>len-n) step=len-n;
    n+=step; va+=step;
  }
  return 0;
}
