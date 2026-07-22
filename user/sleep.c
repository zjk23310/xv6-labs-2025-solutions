#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(int argc, char *argv[])
{
  int ticks;

  // argv[0] 是程序名 sleep，argv[1] 才是等待时间
  //这个是为了判断命令是不是两个字符 比如我输入 sleep 10可以 输入sleep 10 s就不行
  if(argc != 2){
    fprintf(2, "Usage: sleep ticks\n");
    exit(1);
  }

  // 命令行参数是字符串，需要转换为整数
  ticks = atoi(argv[1]);

  // 调用 xv6 已经提供的 pause 系统调用
  pause(ticks);

  exit(0);
}