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
} kmem[NCPU];//使用NCPU

static int stealing = 0;

void
kinit()
{
 for(int i = 0; i < NCPU; i++){
    initlock(&kmem[i].lock, "kmem");
  }//初始化
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  push_off();
  int id = cpuid();
  acquire(&kmem[id].lock);
  r->next = kmem[id].freelist;
  kmem[id].freelist = r;
  release(&kmem[id].lock);
  pop_off();

}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r = 0;

  push_off();
  int id = cpuid();

retry:
  acquire(&kmem[id].lock);
  r = kmem[id].freelist;
  if(r)
    kmem[id].freelist = r->next;
  release(&kmem[id].lock);

  if(r == 0){
    for(int i = 0; i < NCPU; i++){
      if(i == id)
        continue;

      struct run *list = 0;

      __sync_fetch_and_add(&stealing, 1);

      acquire(&kmem[i].lock);
      if(kmem[i].freelist){
        list = kmem[i].freelist;
        kmem[i].freelist = 0;
      }
      release(&kmem[i].lock);

      if(list == 0){
        __sync_fetch_and_sub(&stealing, 1);
        continue;
      }

      struct run *slow = list;
      struct run *fast = list;
      struct run *prev = 0;

      while(fast && fast->next){
        prev = slow;
        slow = slow->next;
        fast = fast->next->next;
      }

      if(prev == 0){
        r = list;
        r->next = 0;

        __sync_fetch_and_sub(&stealing, 1);
        break;
      }

      prev->next = 0;

      acquire(&kmem[i].lock);
      prev->next = kmem[i].freelist;
      kmem[i].freelist = list;
      release(&kmem[i].lock);

      r = slow;

      struct run *rest = r->next;
      r->next = 0;

      if(rest){
        struct run *last = rest;

        while(last->next)
          last = last->next;

        acquire(&kmem[id].lock);
        last->next = kmem[id].freelist;
        kmem[id].freelist = rest;
        release(&kmem[id].lock);
      }

      __sync_fetch_and_sub(&stealing, 1);

      break;
    }
  }

  if(r == 0 && __atomic_load_n(&stealing, __ATOMIC_ACQUIRE) != 0){
    while(__atomic_load_n(&stealing, __ATOMIC_ACQUIRE) != 0)
      ;
    goto retry;
  }

  pop_off();

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}