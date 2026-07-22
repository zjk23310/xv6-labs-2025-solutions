#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fs.h"
#include "kernel/fcntl.h"
#include "kernel/param.h"
#include "user/user.h"

// 取得路径最后一部分的文件名
// 例如 "./a/aa/b" 返回指向 "b" 的指针
static char *
base_name(char *path)
{
  char *p;

  p = path + strlen(path);

  while(p > path && *(p - 1) != '/')
    p--;

  return p;
}

// 找到匹配文件后执行命令
// 例如：find . wc -exec echo hi
// 最终执行：echo hi ./wc
static void
execute_command(char *path, char *cmd_argv[], int cmd_argc)
{
  char *exec_argv[MAXARG];
  int i;
  int pid;

  // 原命令参数 + 文件路径 + 末尾空指针
  if(cmd_argc + 2 > MAXARG){
    fprintf(2, "find: too many exec arguments\n");
    return;
  }

  for(i = 0; i < cmd_argc; i++)
    exec_argv[i] = cmd_argv[i];

  exec_argv[cmd_argc] = path;
  exec_argv[cmd_argc + 1] = 0;

  pid = fork();

  if(pid < 0){
    fprintf(2, "find: fork failed\n");
    return;
  }

  if(pid == 0){
    exec(exec_argv[0], exec_argv);

    // exec成功后不会返回，执行到这里说明失败
    fprintf(2, "find: exec %s failed\n", exec_argv[0]);
    exit(1);
  }

  wait(0);
}

// 处理一个已经匹配的文件
static void
handle_match(char *path, char *cmd_argv[], int cmd_argc)
{
  if(cmd_argv == 0){
    // 普通find：直接输出文件路径
    printf("%s\n", path);
  } else {
    // find -exec：执行指定命令
    execute_command(path, cmd_argv, cmd_argc);
  }
}

// 递归搜索目录树
static void
find(char *path, char *target, char *cmd_argv[], int cmd_argc)
{
  char buf[512];
  char *p;
  int fd;
  struct dirent de;
  struct stat st;

  fd = open(path, O_RDONLY);

  if(fd < 0){
    fprintf(2, "find: cannot open %s\n", path);
    return;
  }

  if(fstat(fd, &st) < 0){
    fprintf(2, "find: cannot stat %s\n", path);
    close(fd);
    return;
  }

  // 如果用户传入的path本身就是普通文件
  if(st.type == T_FILE){
    if(strcmp(base_name(path), target) == 0)
      handle_match(path, cmd_argv, cmd_argc);

    close(fd);
    return;
  }

  // 不是目录，也不是普通文件
  if(st.type != T_DIR){
    close(fd);
    return;
  }

  // 路径 + '/' + 最长目录项名称 + '\0'
  if(strlen(path) + 1 + DIRSIZ + 1 > sizeof(buf)){
    fprintf(2, "find: path too long\n");
    close(fd);
    return;
  }

  strcpy(buf, path);
  p = buf + strlen(buf);

  // 避免路径本身已经以'/'结尾时产生双斜杠
  if(p == buf || *(p - 1) != '/')
    *p++ = '/';

  while(read(fd, &de, sizeof(de)) == sizeof(de)){
    if(de.inum == 0)
      continue;

    // xv6目录项名称固定占DIRSIZ字节，
    // 因此复制后手动补'\0'
    memmove(p, de.name, DIRSIZ);
    p[DIRSIZ] = '\0';

    // 防止递归进入当前目录和父目录
    if(strcmp(p, ".") == 0 || strcmp(p, "..") == 0)
      continue;

    if(stat(buf, &st) < 0){
      fprintf(2, "find: cannot stat %s\n", buf);
      continue;
    }

    if(st.type == T_DIR){
      // 递归进入子目录
      find(buf, target, cmd_argv, cmd_argc);
    } else if(st.type == T_FILE){
      // 只在文件名完全相同时处理
      if(strcmp(base_name(buf), target) == 0)
        handle_match(buf, cmd_argv, cmd_argc);
    }
  }

  close(fd);
}

int
main(int argc, char *argv[])
{
  int cmd_argc;

  if(argc < 3){
    fprintf(2,
            "Usage: find path filename [-exec command args...]\n");
    exit(1);
  }

  // 普通形式：find . b
  if(argc == 3){
    find(argv[1], argv[2], 0, 0);
    exit(0);
  }

  // 带有额外参数时，第4个参数必须是-exec
  if(strcmp(argv[3], "-exec") != 0 || argc < 5){
    fprintf(2,
            "Usage: find path filename [-exec command args...]\n");
    exit(1);
  }

  cmd_argc = argc - 4;

  if(cmd_argc + 2 > MAXARG){
    fprintf(2, "find: too many exec arguments\n");
    exit(1);
  }

  // argv[4]开始是要执行的命令及其原始参数
  find(argv[1], argv[2], &argv[4], cmd_argc);

  exit(0);
}