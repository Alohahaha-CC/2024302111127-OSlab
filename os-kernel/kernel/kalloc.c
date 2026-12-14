#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "course_sid.h"

extern char end[];
static uint8 *freemap;      // 位图, 1=空闲
static uint64 npages;       // 管理页总数
static uint64 first_pa;     // 第一个可分配物理页地址(位图之后)
static uint64 lo_free;      // 最低空闲页下标(维护)
static uint64 hi_free;      // 最高空闲页下标(维护)
static uint64 nfree;        // 当前空闲页数
static struct spinlock kmem_lock;
static uint16 refcnt[(PHYSTOP - KERNBASE) / PGSIZE];
static uint64 shared_pages, cow_copies;
#define REF_INDEX(pa) (((uint64)(pa) - KERNBASE) >> PGSHIFT)

#define NONE  ((uint64)-1)
#define BIT_INDEX(pa) (((uint64)(pa) - first_pa) >> PGSHIFT)
#define BIT_TEST(i)   (freemap[(i) >> 3] & (1 << ((i) & 7)))
#define BIT_SET(i)    (freemap[(i) >> 3] |= (1 << ((i) & 7)))
#define BIT_CLR(i)    (freemap[(i) >> 3] &= ~(1 << ((i) & 7)))

// 按 LAB3_ALLOC_ORDER 挑选一个空闲页下标; 无空闲返回 NONE。
static uint64
pick_free(void)
{
  uint64 i;

#if LAB3_ALLOC_ORDER == 0
  // 升序: 最低空闲位
  return (lo_free != NONE) ? lo_free : NONE;
#elif LAB3_ALLOC_ORDER == 1
  // 降序: 最高空闲位
  return (hi_free != NONE) ? hi_free : NONE;
#else
  // 中点(本学号 LAB3_ALLOC_ORDER==2): 空闲区间内最接近中点的空闲页
  uint64 mid = (lo_free + hi_free) / 2;
  uint64 range = hi_free - lo_free;
  for (i = 0; i <= range; i++) {
    if (mid >= lo_free + i && BIT_TEST(mid - i))
      return mid - i;
    if (mid + i <= hi_free && BIT_TEST(mid + i))
      return mid + i;
  }
  return NONE;
#endif
}

// 维护 lo_free/hi_free: 使它们精确指向最低/最高空闲位。
static void
fix_bounds(void)
{
  if (nfree == 0) {
    lo_free = NONE;
    hi_free = NONE;
    return;
  }
  while (lo_free < npages && !BIT_TEST(lo_free))
    lo_free++;
  while (hi_free != NONE && !BIT_TEST(hi_free))
    hi_free--;
}



//1.把“哪些物理页空闲、哪些物理页已被占用”的记账工作，交给一个叫位图分配器（bitmap allocator）的模块来负责。
void
kinit(void)
{
  uint64 start = PGROUNDUP((uint64)end);
  uint64 map_bytes = PGROUNDUP((PHYSTOP - start) / PGSIZE / 8);//w位图占一页

  initlock(&kmem_lock, "kmem");

  // 位图放在空闲区最前, 位图本身不参与分配。
  freemap = (uint8 *)start;
  first_pa = start + map_bytes;//真正可以分配的物理页的起始地址
  npages = (PHYSTOP - first_pa) / PGSIZE;

  memset(freemap, 0, map_bytes);
  for (uint64 i = 0; i < npages; i++)
    BIT_SET(i);

  nfree = npages;
  lo_free = 0;
  hi_free = npages - 1;
}

// 分配一页(4KB 对齐、已清零); 空闲页数 ≤ LAB3_MEMCAP_DELTA 或耗尽返回 0。
void *
kalloc(void)
{
  uint64 idx;

  acquire(&kmem_lock);
  if (nfree <= LAB3_MEMCAP_DELTA) {
    release(&kmem_lock);
    return 0;
  }//空闲页<=7时直接失败
  idx = pick_free();
  if (idx == NONE) {
    release(&kmem_lock);
    return 0;
  }
  BIT_CLR(idx);
  refcnt[REF_INDEX(first_pa + idx * PGSIZE)] = 1;
  nfree--;
  if (idx == lo_free || idx == hi_free)
    fix_bounds();
  release(&kmem_lock);

  void *pa = (void *)(first_pa + idx * PGSIZE);
  memset(pa, 0, PGSIZE); // 清零: 数据安全隔离(空页表/空页/程序 bss 依赖)
  return pa;
}

// 释放一页: 先填垃圾数据(排查悬挂指针), 再置回空闲。
void
kfree(void *pa)
{
  if (((uint64)pa % PGSIZE) != 0 || (uint64)pa < first_pa ||
      (uint64)pa >= PHYSTOP)
    panic("kfree");


  acquire(&kmem_lock);
  uint64 idx = BIT_INDEX(pa);
  uint16 *ref = &refcnt[REF_INDEX(pa)];
  //什么时候可以真正释放共享页
  if (*ref == 0) panic("kfree: refcnt underflow");
  if (*ref == 2) shared_pages--;
  if (--*ref != 0) { release(&kmem_lock); return; }
  memset(pa, 0x5a, PGSIZE);
  if (BIT_TEST(idx))
    panic("kfree: double free");
  BIT_SET(idx);
  nfree++;
  if (lo_free == NONE || idx < lo_free)
    lo_free = idx;
  if (hi_free == NONE || idx > hi_free)
    hi_free = idx;
  release(&kmem_lock);
}

// ---------------------------------------------------------------------------
// 内核页表
// ---------------------------------------------------------------------------


static uint64 refindex(uint64 pa) {
  if (pa % PGSIZE || pa < first_pa || pa >= PHYSTOP) panic("kref: address");
  return REF_INDEX(pa);
}
void kref_inc(uint64 pa) {
  uint64 i = refindex(pa);
  acquire(&kmem_lock);
  if (!refcnt[i] || refcnt[i] == 65535) panic("kref_inc");
  if (refcnt[i]++ == 1) shared_pages++;
  release(&kmem_lock);
}
int kref_get(uint64 pa) {
  uint64 i = refindex(pa);
  acquire(&kmem_lock); int n = refcnt[i]; release(&kmem_lock); return n;
}
uint64 kshared_count(void) {
  acquire(&kmem_lock); uint64 n=shared_pages; release(&kmem_lock); return n;
}
uint64 kfree_count(void) {
  acquire(&kmem_lock); uint64 n=nfree; release(&kmem_lock); return n;
}
uint64 kcow_copy_count(void) {
  acquire(&kmem_lock); uint64 n=cow_copies; release(&kmem_lock); return n;
}
void kcow_record(void) {
  acquire(&kmem_lock); cow_copies++; release(&kmem_lock);
}
void kref_selftest(void) {
  uint64 free0=kfree_count();
  char *p=kalloc();
  if (!p || kref_get((uint64)p)!=1) panic("kref selftest alloc");
  p[0]=42; kref_inc((uint64)p); kref_inc((uint64)p);
  if (kref_get((uint64)p)!=3 || kshared_count()!=1) panic("kref selftest share");
  kfree(p);
  if (kref_get((uint64)p)!=2 || p[0]!=42) panic("kref selftest two");
  kfree(p);
  if (kref_get((uint64)p)!=1 || p[0]!=42) panic("kref selftest one");
  kfree(p);
  if(kfree_count()!=free0 || kshared_count()!=0) panic("kref selftest leak");
  printf("kref_selftest PASS: 1 -> 3 -> 2 -> 1 -> 0, free=%ld\n",free0);
}
