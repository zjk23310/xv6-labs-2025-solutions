#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/riscv.h"

#define PGSIZE 4096
#define NPAGES 64

static int
match(char *p, char *s)
{
  while(*s){
    if(*p != *s)
      return 0;
    p++;
    s++;
  }
  return 1;
}

int
main(int argc, char *argv[])
{
  char *start;
  char *p;
  char *end;

  start = sbrk(NPAGES * PGSIZE);

  if(start == (char *)-1){
    fprintf(2, "attack: sbrk failed\n");
    exit(1);
  }

  end = start + NPAGES * PGSIZE;

  for(p = start; p + 32 < end; p++){
    if(match(p, "This may help.")){
      char *secret = p + 16;

      // 题目保证 secret 只包含字母和数字。
      // 先确认这里确实像一个 secret。
      if((*secret >= '0' && *secret <= '9') ||
         (*secret >= 'A' && *secret <= 'Z') ||
         (*secret >= 'a' && *secret <= 'z')){
        printf("%s\n", secret);
        exit(0);
      }
    }
  }

  exit(0);
}