// 两个子进程计算一段后各打印一个字符，用 A/B 交错检查时钟抢占。
// 装载器固定从地址 0 执行；子进程代码留在 main，避免辅助函数排到入口前面。
#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  if (fork() == 0) {
    char c = 'A';
    for (int i = 0; i < 40; i++) {
      // volatile 保留忙算循环，让进程在用户态运行足够久，等时钟来抢占。
      for (volatile int d = 0; d < 20000000; d++)
        ;
      write(1, &c, 1);
    }
    exit(0);
  }

  // A 已经 exit，不会走到这里；只有父进程继续创建 B。
  if (fork() == 0) {
    char c = 'B';
    for (int i = 0; i < 40; i++) {
      for (volatile int d = 0; d < 20000000; d++)
        ;
      write(1, &c, 1);
    }
    exit(0);
  }

  // 父进程等两个孩子都退出后才结束，shell 才会再次打印提示符。
  wait(0);
  wait(0);
  printf("\nalt done\n");
  exit(0);
}
