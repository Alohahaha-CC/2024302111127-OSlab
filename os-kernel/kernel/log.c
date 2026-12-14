#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "buf.h"
#include "course_sid.h"
// 15 槽中最多固定 12 槽，余下 3 槽留给查找和提交时搬运日志块。
#define LOG_PIN_CAP ((LAB6_BUF_SLOTS-3<LAB6_LOG_BLOCKS)?LAB6_BUF_SLOTS-3:LAB6_LOG_BLOCKS)
#define OP_MAX_BLOCKS ((LOG_PIN_CAP<MAXOPBLOCKS)?LOG_PIN_CAP:MAXOPBLOCKS)
struct logheader { int n; int block[LAB6_LOG_BLOCKS]; };
static struct { struct spinlock lock; int start,dev,outstanding,committing; uint size; struct logheader lh; } log;
static void hook(int stage) { if(crash_should_fire(stage)) crash_at(stage); }
static void write_head(void) {
  struct buf *b=bread(log.dev,log.start);
  // n>0 的头块写完，事务才算提交；n=0 则表示没有待恢复事务。
  memmove(b->data,&log.lh,sizeof(log.lh)); bwrite(b); brelse(b);
}
static void install_trans(int recovering) {
  for(int i=0;i<log.lh.n;i++) {
    struct buf *l=bread(log.dev,log.start+1+i), *d=bread(log.dev,log.lh.block[i]);
    memmove(d->data,l->data,BSIZE); bwrite(d);
    // 重启后没有上次的内存引用，恢复时不能再减固定计数。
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
  // 头中有记录，说明上次已提交；全部覆盖写回后再清头，重复恢复结果也一样。
  if(log.lh.n) { install_trans(1); log.lh.n=0; write_head(); }
}
void begin_op(void) {
  acquire(&log.lock);
  // 已登记的块加上所有操作的预留预算不能超过缓存上限，不能只看磁盘日志容量。
  while(log.committing || log.lh.n+(log.outstanding+1)*OP_MAX_BLOCKS>LOG_PIN_CAP) sleep(&log,&log.lock);
  log.outstanding++; release(&log.lock);
}
void log_write(struct buf *b) {
  if(!holdingsleep(&b->lock)) panic("log_write lock");
  acquire(&log.lock);
  if(log.outstanding<1) panic("log outside transaction");
  // 同一块只登记一次，后续修改直接合并在缓存里，也不重复 bpin。
  int i; for(i=0;i<log.lh.n;i++) if(log.lh.block[i]==b->blockno) break;
  if(i==log.lh.n) {
    if(i>=LOG_PIN_CAP || i>=LAB6_LOG_BLOCKS) panic("too big a transaction");
    // 固定引用让 refcnt 保持大于 0，提交前绝不能把脏块提前写回原位。
    log.lh.block[log.lh.n++]=b->blockno; bpin(b);
  }
  b->dirty=1;
  release(&log.lock);
}
void end_op(void) {
  acquire(&log.lock);
  if(log.outstanding<1) panic("end_op");
  // 最后一个操作退出时才提交，避免还有人修改这批日志对应的缓存。
  if(--log.outstanding) { wakeup(&log); release(&log.lock); return; }
  // 提交会等待磁盘，必须先放开自旋锁；committing 阻止新操作进入。
  log.committing=1; release(&log.lock);
  if(log.lh.n) {
    // 第一步：只写日志数据区，原位块保持旧内容。阶段 1 在写到一半时触发。
    for(int i=0;i<log.lh.n;i++) {
      struct buf *l=bread(log.dev,log.start+1+i),*d=bread(log.dev,log.lh.block[i]);
      memmove(l->data,d->data,BSIZE); bwrite(l); brelse(d); brelse(l);
      if(i+1==(log.lh.n+1)/2) hook(1);
    }
    // 第二步：写头是提交点；阶段 2 在提交前，阶段 3 在提交后。
    // 第三步：日志覆盖原位块；阶段 4 在 install_trans 内，阶段 5 在全部覆盖后。
    hook(2); write_head(); hook(3); install_trans(0); hook(5);
    // 第四步：原位块都已写完，再清空头，结束这次提交。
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
