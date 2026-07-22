#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static char separators[] = " -\r\t\n./,";

// 判断字符是否属于合法分隔符
int
is_separator(char c)
{
  return strchr(separators, c) != 0;
}

// 读取并处理一个文件
void
process_file(int fd)
{
  char c;
  int number = 0;

  // 是否正在读取一串数字
  int in_number = 0;

  // 数字左边是否为合法分隔符
  // 文件开头被视为合法分隔符，所以初始值为 1
  int valid_left = 1;

  while(read(fd, &c, 1) == 1){
    if(c >= '0' && c <= '9'){
      // 当前字符是数字
      if(!in_number){
        in_number = 1;
        number = 0;
      }

      number = number * 10 + (c - '0');
    } else {
      // 当前字符不是数字，说明之前的数字串结束
      if(in_number){
        // 一个合法数字必须左右都是分隔符
        if(valid_left &&
           is_separator(c) &&
           (number % 5 == 0 || number % 6 == 0)){
          printf("%d\n", number);
        }

        in_number = 0;
        number = 0;
      }

      // 当前字符决定下一个数字的左边是否合法
      valid_left = is_separator(c);
    }
  }

  // 文件结尾相当于一个隐式分隔符
  if(in_number &&
     valid_left &&
     (number % 5 == 0 || number % 6 == 0)){
    printf("%d\n", number);
  }
}

int
main(int argc, char *argv[])
{
  int fd;
  int i;

  if(argc < 2){
    fprintf(2, "Usage: sixfive file...\n");
    exit(1);
  }

  // 支持一次处理一个或多个文件
  for(i = 1; i < argc; i++){
    fd = open(argv[i], O_RDONLY);

    if(fd < 0){
      fprintf(2, "sixfive: cannot open %s\n", argv[i]);
      continue;
    }

    process_file(fd);
    close(fd);
  }

  exit(0);
}