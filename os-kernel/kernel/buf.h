#ifndef BUF_H
#define BUF_H
#include "sleeplock.h"
#include "fs.h"
struct buf {
  int valid, disk, dirty;
  uint dev, blockno, refcnt;
  uint64 frequency, stamp;
  struct sleeplock lock;
  uchar data[BSIZE];
};
#endif
