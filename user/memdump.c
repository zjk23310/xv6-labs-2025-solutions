#include "kernel/types.h"
#include "user/user.h"
#include "kernel/fcntl.h"

void memdump(char *fmt, char *data);

int
main(int argc, char *argv[])
{
  if(argc == 1){
    printf("Example 1:\n");
    int a[2] = { 61810, 2025 };
    memdump("ii", (char*) a);
    
    printf("Example 2:\n");
    memdump("S", "a string");
    
    printf("Example 3:\n");
    char *s = "another";
    memdump("s", (char *) &s);

    struct sss {
      char *ptr;
      int num1;
      short num2;
      char byte;
      char bytes[8];
    } example;
    
    example.ptr = "hello";
    example.num1 = 1819438967;
    example.num2 = 100;
    example.byte = 'z';
    strcpy(example.bytes, "xyzzy");
    
    printf("Example 4:\n");
    memdump("pihcS", (char*) &example);
    
    printf("Example 5:\n");
    memdump("sccccc", (char*) &example);
  } else if(argc == 2){
    // format in argv[1], up to 512 bytes of data from standard input.
    char data[512];
    int n = 0;
    memset(data, '\0', sizeof(data));
    while(n < sizeof(data)){
      int nn = read(0, data + n, sizeof(data) - n);
      if(nn <= 0)
        break;
      n += nn;
    }
    memdump(argv[1], data);
  } else {
    printf("Usage: memdump [format]\n");
    exit(1);
  }
  exit(0);
}

void
memdump(char *fmt, char *data)
{
  // Your code here.
  int value_i;
  short value_h;
  uint64 value_p;
  char *value_s;

  while(*fmt != '\0'){
    switch(*fmt){
    case 'i':
      // 读取接下来的4字节，作为32位整数
      memmove(&value_i, data, sizeof(value_i));
      printf("%d\n", value_i);
      data += sizeof(value_i);
      break;

    case 'p':
      // 读取接下来的8字节，作为64位整数并用十六进制输出
      memmove(&value_p, data, sizeof(value_p));
      printf("%lx\n", value_p);
      data += sizeof(value_p);
      break;

    case 'h':
      // 读取接下来的2字节，作为16位整数
      memmove(&value_h, data, sizeof(value_h));
      printf("%d\n", value_h);
      data += sizeof(value_h);
      break;

    case 'c':
      // 读取接下来的1字节，作为ASCII字符
      printf("%c\n", *data);
      data += 1;
      break;

    case 's':
      // 接下来的8字节存放的是一个字符串指针
      memmove(&value_s, data, sizeof(value_s));
      printf("%s\n", value_s);
      data += sizeof(value_s);
      break;

    case 'S':
      // 从当前位置开始，数据本身就是以'\0'结尾的字符串
      printf("%s\n", data);
      data += strlen(data) + 1;
      break;

    default:
      fprintf(2, "memdump: unknown format %c\n", *fmt);
      return;
    }

    fmt++;
  }
}
