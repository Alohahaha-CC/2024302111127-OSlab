#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "buf.h"
#include "course_sid.h"
#define LOG_PIN_CAP ((LAB6_BUF_SLOTS-3<LAB6_LOG_BLOCKS)?LAB6_BUF_SLOTS-3:LAB6_LOG_BLOCKS)
#define OP_MAX_BLOCKS ((LOG_PIN_CAP<MAXOPBLOCKS)?LOG_PIN_CAP:MAXOPBLOCKS)
struct logheader { int n; int block[LAB6_LOG_BLOCKS]; };
static struct { struct spinlock lock; int start,dev,outstanding,committing; uint size; struct logheader lh; } log;
static void hook(int stage) { if(crash_should_fire(stage)) crash_at(stage); }
static void write_head(void) {
  struct buf *b=bread(log.dev,log.start);
  memmove(b->data,&log.lh,sizeof(log.lh)); bwrite(b); brelse(b);
}
static void install_trans(int recovering) {
  for(int i=0;i<log.lh.n;i++) {
    struct buf *l=bread(log.dev,log.start+1+i), *d=bread(log.dev,log.lh.block[i]);
    memmove(d->data,l->data,BSIZE); bwrite(d);
    if(!recovering) bunpin(d);
    brelse(d); brelse(l);
    if(!recovering && i+1==(log.lh.n+1)/2) hook(4);
  }
}
void initlog(int dev,struct superblock *sb) {
  initlock(&log.lock,"log"); log.start=sb->logstart; log.dev=dev; log.size=sb->size;
  if(sb->nlog!=LAB6_LOG_BLOCKS+1) panic("log size");
  struct buf *b=bread(dev,log.start); memmove(&log.lh,b->data,sizeof(log.lh)); brelse(b);
  if(log.lh.n<0 || log.lh.n>LAB6_LOG_BLOCKS) panic("log header");
  for(int i=0;i<log.lh.n;i++) if(log.lh.block[i]<log.start+sb->nlog || log.lh.block[i]>=sb->size) panic("log target");
  printf("[log] recovery header.n=%d\n",log.lh.n);
  if(log.lh.n) { install_trans(1); log.lh.n=0; write_head(); }
}
void begin_op(void) {
  acquire(&log.lock);
  while(log.committing || log.lh.n+(log.outstanding+1)*OP_MAX_BLOCKS>LOG_PIN_CAP) sleep(&log,&log.lock);
  log.outstanding++; release(&log.lock);
}
void log_write(struct buf *b) {
  if(!holdingsleep(&b->lock)) panic("log_write lock");
  acquire(&log.lock);
  if(log.outstanding<1) panic("log outside transaction");
  int i; for(i=0;i<log.lh.n;i++) if(log.lh.block[i]==b->blockno) break;
  if(i==log.lh.n) {
    if(i>=LOG_PIN_CAP || i>=LAB6_LOG_BLOCKS) panic("too big a transaction");
    log.lh.block[log.lh.n++]=b->blockno; bpin(b);
  }
  b->dirty=1;
  release(&log.lock);
}
void end_op(void) {
  acquire(&log.lock);
  if(log.outstanding<1) panic("end_op");
  if(--log.outstanding) { wakeup(&log); release(&log.lock); return; }
  log.committing=1; release(&log.lock);
  if(log.lh.n) {
    for(int i=0;i<log.lh.n;i++) {
      struct buf *l=bread(log.dev,log.start+1+i),*d=bread(log.dev,log.lh.block[i]);
      memmove(l->data,d->data,BSIZE); bwrite(l); brelse(d); brelse(l);
      if(i+1==(log.lh.n+1)/2) hook(1);
    }
    hook(2); write_head(); hook(3); install_trans(0); hook(5);
    log.lh.n=0; write_head();
  }
  acquire(&log.lock); log.committing=0; wakeup(&log); release(&log.lock);
}

void log_selftest(void) {
  // Free tail block is scratch; restore its bytes before exposing the filesystem.
  static uchar saved[BSIZE];
  struct buf *b=bread(log.dev,log.size-1);
  memmove(saved,b->data,BSIZE); brelse(b);
  begin_op(); b=bread(log.dev,log.size-1);
  for(int i=0;i<5;i++) { b->data[0]=i; log_write(b); }
  if(log.lh.n!=1) panic("log absorption");
  brelse(b); end_op();
  b=bread(log.dev,log.size-1);
  // Force an actual disk read, rather than checking the cached version.
  virtio_disk_rw(b,0);
  if(b->data[0]!=4)panic("log persistence");
  memmove(b->data,saved,BSIZE); bwrite(b); brelse(b);
  printf("log_selftest PASS: 5 writes, 1 slot, 4 absorbed, persisted\n");
}
