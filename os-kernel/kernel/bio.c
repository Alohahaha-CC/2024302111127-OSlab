#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "buf.h"
#include "course_sid.h"

static struct {
  struct spinlock lock;
  struct buf buf[LAB6_BUF_SLOTS];
  uint64 clock;
  int evicting;
} bcache;

void binit(void) {
  initlock(&bcache.lock, "bcache");
  for(int i=0;i<LAB6_BUF_SLOTS;i++)
    initsleeplock(&bcache.buf[i].lock, "buffer");
}

static struct buf *bget(uint dev, uint blockno) {
  acquire(&bcache.lock);
  while(bcache.evicting) sleep(&bcache,&bcache.lock);
  struct buf *victim=0;
  for(int i=0;i<LAB6_BUF_SLOTS;i++) {
    struct buf *b=&bcache.buf[i];
    if(b->dev==dev && b->blockno==blockno) {
      b->refcnt++; b->frequency++; b->stamp=++bcache.clock;
      release(&bcache.lock); acquiresleep(&b->lock); return b;
    }
    if(b->refcnt==0 && (!victim || !b->valid ||
       (victim->valid && (b->frequency<victim->frequency ||
        (b->frequency==victim->frequency && b->stamp<victim->stamp))))) victim=b;
  }
  if(!victim) panic("bget: no buffers");
  // Reserve the old identity while flushing: competing lookups wait on its lock.
  victim->refcnt=1;
  bcache.evicting=1;
  release(&bcache.lock);
  acquiresleep(&victim->lock);
  if(victim->dirty) { virtio_disk_rw(victim,1); victim->dirty=0; }
  acquire(&bcache.lock);
  // Dirty buffers outside WAL are only used by the single-process boot selftest.
  if(victim->refcnt!=1) panic("bget: dirty eviction raced");
  victim->dev=dev; victim->blockno=blockno; victim->valid=0;
  victim->frequency=1; victim->stamp=++bcache.clock;
  bcache.evicting=0; wakeup(&bcache);
  release(&bcache.lock);
  return victim;
}
struct buf *bread(uint dev,uint blockno) {
  struct buf *b=bget(dev,blockno);
  if(!b->valid) { virtio_disk_rw(b,0); b->valid=1; }
  return b;
}
void bwrite(struct buf *b) {
  if(!holdingsleep(&b->lock)) panic("bwrite");
  virtio_disk_rw(b,1); b->dirty=0;
}
void brelse(struct buf *b) {
  if(!holdingsleep(&b->lock)) panic("brelse");
  releasesleep(&b->lock);
  acquire(&bcache.lock); b->refcnt--; release(&bcache.lock);
}
void bpin(struct buf *b) { acquire(&bcache.lock); b->refcnt++; release(&bcache.lock); }
void bunpin(struct buf *b) { acquire(&bcache.lock); if(!b->refcnt) panic("bunpin"); b->refcnt--; release(&bcache.lock); }

// Only run at boot after recovery; log data blocks are scratch while header.n=0.
void bio_selftest(void) {
  struct buf *held[LAB6_BUF_SLOTS];
  // Recovery may have populated hot log buffers; start the policy test cold.
  for(int i=0;i<LAB6_BUF_SLOTS;i++) {
    struct buf *b=&bcache.buf[i];
    if(b->refcnt || b->dirty) panic("cache selftest busy");
    b->valid=0; b->dev=0; b->blockno=0; b->frequency=0;
  }
  for(int i=0;i<LAB6_BUF_SLOTS;i++) {
    held[i]=bread(ROOTDEV,3+i);
    held[i]->data[0]=0x5a+i; held[i]->dirty=1;
  }
  for(int i=0;i<LAB6_BUF_SLOTS;i++) brelse(held[i]);
  // Make the first block hot. LFU must evict the second block next.
  struct buf *b=bread(ROOTDEV,3);
  if(b!=held[0]) panic("cache hit");
  brelse(b);
  b=bread(ROOTDEV,3+LAB6_BUF_SLOTS);
  if(b!=held[1]) panic("LFU victim");
  brelse(b);
  b=bread(ROOTDEV,4);
  if(b->data[0]!=0x5b) panic("dirty eviction");
  brelse(b);
  // Flush and invalidate test slots, so test history cannot bias normal LFU.
  for(int i=0;i<LAB6_BUF_SLOTS;i++) {
    b=&bcache.buf[i]; acquiresleep(&b->lock);
    if(b->dirty)bwrite(b);
    b->valid=0; b->dev=0; b->blockno=0; b->frequency=0;
    releasesleep(&b->lock);
  }
  printf("bio_selftest PASS: hit, LFU order, dirty eviction, slots=%d\n",LAB6_BUF_SLOTS);
}
