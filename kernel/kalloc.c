// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

//计数数组
struct {
  struct spinlock lock;
  int count[(PHYSTOP - KERNBASE) / PGSIZE];
} ref;
//索引函数
static int
refindex(uint64 pa)
{
  return (pa - KERNBASE) / PGSIZE;
}
//增加引用计数
void
kaddref(uint64 pa)
{
  acquire(&ref.lock);
  ref.count[refindex(pa)]++;
  release(&ref.lock);
}
//获取
int
kgetref(uint64 pa)
{
  int n;

  acquire(&ref.lock);
  n = ref.count[refindex(pa)];
  release(&ref.lock);

  return n;
}
void
kinit()
{
  initlock(&kmem.lock, "kmem");
  initlock(&ref.lock, "ref");
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;

  p = (char*)PGROUNDUP((uint64)pa_start);

  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE){
    acquire(&ref.lock);
    ref.count[refindex((uint64)p)] = 1;
    release(&ref.lock);

    kfree(p);
  }
}
// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;
  int index;

  if(((uint64)pa % PGSIZE) != 0 ||
     (char*)pa < end ||
     (uint64)pa >= PHYSTOP)
    panic("kfree");

  index = refindex((uint64)pa);

  // 当前进程不再引用这个物理页
  acquire(&ref.lock);

  ref.count[index]--;

  // 还有其他页表在引用它，不能真正释放
  if(ref.count[index] > 0){
    release(&ref.lock);
    return;
  }

  // 引用计数不应该小于 0
  if(ref.count[index] < 0){
    release(&ref.lock);
    panic("kfree ref");
  }

  release(&ref.lock);

  // refcount == 0，到这里才可以真正释放物理页

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}
// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r)
    kmem.freelist = r->next;
  release(&kmem.lock);

  if(r){
    memset((char*)r, 5, PGSIZE);

    // 新分配的物理页当前只有一个引用
    acquire(&ref.lock);
    ref.count[refindex((uint64)r)] = 1;
    release(&ref.lock);
  }

  return (void*)r;
}

