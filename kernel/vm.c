#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];  // kernel.ld sets this to end of kernel code.

extern char trampoline[]; // trampoline.S

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t) kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // uart registers
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

  // PLIC
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext-KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of.
  kvmmap(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP-(uint64)etext, PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);
  
  return kpgtbl;
}

// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  if(mappages(kpgtbl, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

// Initialize the kernel_pagetable, shared by all CPUs.
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch the current CPU's h/w page table register to
// the kernel's page table, and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();

  w_satp(MAKE_SATP(kernel_pagetable));

  // flush stale entries from the TLB.
  sfence_vma();
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if(va >= MAXVA)
    panic("walk");

  for(int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if(*pte & PTE_V) {
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      if(!alloc || (pagetable = (pde_t*)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;
    }
  }
  return &pagetable[PX(0, va)];
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if(va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if(pte == 0)
    return 0;
  if((*pte & PTE_V) == 0)
    return 0;
  if((*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  return pa;
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("mappages: va not aligned");

  if((size % PGSIZE) != 0)
    panic("mappages: size not aligned");

  if(size == 0)
    panic("mappages: size");
  
  a = va;
  last = va + size - PGSIZE;
  for(;;){
    if((pte = walk(pagetable, a, 1)) == 0)
      return -1;
    if(*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    if(a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t) kalloc();
  if(pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory.
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  for(a = va; a < va + npages*PGSIZE; a += PGSIZE){
    if((pte = walk(pagetable, a, 0)) == 0) // leaf page table entry allocated?
      continue;   
    if((*pte & PTE_V) == 0)  // has physical page been allocated?
      continue;
    if(do_free){
      uint64 pa = PTE2PA(*pte);
      kfree((void*)pa);
    }
    *pte = 0;
  }
}

// Allocate PTEs and physical memory to grow a process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  char *mem;
  uint64 a;

  if(newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  for(a = oldsz; a < newsz; a += PGSIZE){
    mem = kalloc();
    if(mem == 0){
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);
    if(mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_R|PTE_U|xperm) != 0){
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }
  return newsz;
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if(newsz >= oldsz)
    return oldsz;

  if(PGROUNDUP(newsz) < PGROUNDUP(oldsz)){
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V) && (pte & (PTE_R|PTE_W|PTE_X)) == 0){
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if(pte & PTE_V){
      panic("freewalk: leaf");
    }
  }
  kfree((void*)pagetable);
}

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if(sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz)/PGSIZE, 1);
  freewalk(pagetable);
}

// Given a parent process's page table, copy
// its memory into a child's page table.
// Copies both the page table and the
// physical memory.
// returns 0 on success, -1 on failure.
// frees any allocated pages on failure.
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  pte_t *pte;
  uint64 pa, i;
  uint flags;
  char *mem;

  for(i = 0; i < sz; i += PGSIZE){
    if((pte = walk(old, i, 0)) == 0)
      continue;   // page table entry hasn't been allocated
    if((*pte & PTE_V) == 0)
      continue;   // physical page hasn't been allocated
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);
    if((mem = kalloc()) == 0)
      goto err;
    memmove(mem, (char*)pa, PGSIZE);
    if(mappages(new, i, PGSIZE, (uint64)mem, flags) != 0){
      kfree(mem);
      goto err;
    }
  }
  return 0;

 err:
  uvmunmap(new, 0, i / PGSIZE, 1);
  return -1;
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  
  pte = walk(pagetable, va, 0);
  if(pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  while(len > 0){
    va0 = PGROUNDDOWN(dstva);
    if(va0 >= MAXVA)
      return -1;
  
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 0)) == 0) {
        return -1;
      }
    }

    pte = walk(pagetable, va0, 0);
    // forbid copyout over read-only user text pages.
    if((*pte & PTE_W) == 0)
      return -1;
      
    n = PGSIZE - (dstva - va0);
    if(n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
int
copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;

  while(len > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 0)) == 0) {
        return -1;
      }
    }
    n = PGSIZE - (srcva - va0);
    if(n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
int
copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  while(got_null == 0 && max > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if(n > max)
      n = max;

    char *p = (char *) (pa0 + (srcva - va0));
    while(n > 0){
      if(*p == '\0'){
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if(got_null){
    return 0;
  } else {
    return -1;
  }
}

// allocate and map user memory if process is referencing a page
// that was lazily allocated in sys_sbrk().
// returns 0 if va is invalid or already mapped, or if
// out of physical memory, and physical address if successful.
uint64
vmfault(pagetable_t pagetable, uint64 va, int read)
{
  uint64 mem;
  struct proc *p = myproc();

  if (va >= p->sz)
    return 0;
  va = PGROUNDDOWN(va);
  if(ismapped(pagetable, va)) {
    return 0;
  }
  mem = (uint64) kalloc();
  if(mem == 0)
    return 0;
  memset((void *) mem, 0, PGSIZE);
  if (mappages(p->pagetable, va, PGSIZE, mem, PTE_W|PTE_U|PTE_R) != 0) {
    kfree((void *)mem);
    return 0;
  }
  return mem;
}

int
ismapped(pagetable_t pagetable, uint64 va)
{
  pte_t *pte = walk(pagetable, va, 0);
  if (pte == 0) {
    return 0;
  }
  if (*pte & PTE_V){
    return 1;
  }
  return 0;
}
//mmap缺页函数
int
mmapfault(struct proc *p, uint64 va, int write)
{
  struct vma *vma = 0;

  // 查找包含缺页地址的 VMA。
  for(int i = 0; i < NVMA; i++){
    if(p->vmas[i].used &&
       va >= p->vmas[i].addr &&
       va < p->vmas[i].addr + p->vmas[i].length){
      vma = &p->vmas[i];
      break;
    }
  }

  // 地址不属于 mmap 区域。
  if(vma == 0)
    return 0;

  /*
   * store page fault，但 VMA 没有写权限。
   * 必须返回失败，让 usertrap 杀死进程。
   */
  if(write && !(vma->prot & PROT_WRITE))
    return -1;

  /*
   * load page fault要求映射至少具有读权限。
   * 可执行页面也可能因为取指而涉及权限，但当前接口
   * 主要处理 load/store page fault。
   */
  if(!write && !(vma->prot & PROT_READ))
    return -1;

  uint64 va0 = PGROUNDDOWN(va);

  /*
   * 页面已经存在时不能再次调用 mappages()。
   * 这种情况通常是写入只读页面造成的保护异常。
   */
  pte_t *pte = walk(p->pagetable, va0, 0);

  if(pte != 0 && (*pte & PTE_V))
    return -1;

  char *mem = kalloc();

  if(mem == 0)
    return -1;

  memset(mem, 0, PGSIZE);

  uint64 page_offset = va0 - vma->addr;

  if(page_offset >= vma->length){
    kfree(mem);
    return -1;
  }

  uint64 file_offset =
      vma->offset + page_offset;

  uint64 read_length = PGSIZE;

  // 最后一页可能不足一页。
  if(page_offset + read_length > vma->length)
    read_length = vma->length - page_offset;

  ilock(vma->file->ip);

  int n = readi(vma->file->ip,
                0,
                (uint64)mem,
                file_offset,
                read_length);

  iunlock(vma->file->ip);

  if(n < 0){
    kfree(mem);
    return -1;
  }

  int perm = PTE_U;

  if(vma->prot & PROT_READ)
    perm |= PTE_R;

  /*
   * RISC-V 的可写叶子页同时应当可读。
   */
  if(vma->prot & PROT_WRITE)
    perm |= PTE_R | PTE_W;

  if(vma->prot & PROT_EXEC)
    perm |= PTE_X;

  if(mappages(p->pagetable,
              va0,
              PGSIZE,
              (uint64)mem,
              perm) != 0){
    kfree(mem);
    return -1;
  }

  // 1 表示 mmap 缺页成功处理。
  return 1;
}
static int
mmap_writeback(struct file *f,
               uint64 srcva,
               uint64 file_offset,
               uint64 length)
{
  /*
   * 与 filewrite() 一样，将一次大写入拆成多个事务，
   * 防止一次事务占用过多日志块。
   */
  uint64 max =
      ((MAXOPBLOCKS - 1 - 1 - 2) / 2) * BSIZE;

  uint64 written_total = 0;

  while(written_total < length){
    uint64 count = length - written_total;

    if(count > max)
      count = max;

    begin_op();

    ilock(f->ip);

    /*
     * user_src = 1：
     * srcva 是当前进程中的用户虚拟地址，
     * writei() 会通过 copyin() 读取映射页面。
     */
    int written = writei(f->ip,
                         1,
                         srcva + written_total,
                         (uint)(file_offset + written_total),
                         (uint)count);

    iunlock(f->ip);

    end_op();

    printf("writeback: src=0x%lx off=%d count=%d written=%d\n",
           srcva + written_total,
           (int)(file_offset + written_total),
           (int)count,
           written);

    if(written < 0 || (uint64)written != count)
      return -1;

    written_total += written;
  }

  return 0;
}

// Unmap a range belonging to one VMA.
//
// The lab guarantees that the range removes:
// 1. the beginning of a VMA;
// 2. the end of a VMA; or
// 3. the entire VMA.
//
// It will not punch a hole in the middle.
int
mmap_unmap(struct proc *p, uint64 addr, uint64 length)
{
  if(length == 0)
    return -1;

  // munmap 的地址应当按页对齐。
  if(addr % PGSIZE != 0)
    return -1;

  uint64 end = addr + length;

  // 检查整数溢出。
  if(end < addr)
    return -1;

  struct vma *vma = 0;

  /*
   * 找到完整包含 [addr, end) 的 VMA。
   */
  for(int i = 0; i < NVMA; i++){
    if(!p->vmas[i].used)
      continue;

    uint64 vma_end =
        p->vmas[i].addr + p->vmas[i].length;

    if(addr >= p->vmas[i].addr &&
       end <= vma_end){
      vma = &p->vmas[i];
      break;
    }
  }

  if(vma == 0)
    return -1;

  /*
   * 保存原始 VMA 信息。
   * 后面可能会修改 vma 中的字段。
   */
  uint64 old_addr = vma->addr;
  uint64 old_length = vma->length;
  uint64 old_offset = vma->offset;
  uint64 old_end = old_addr + old_length;

  /*
   * 实验只要求解除：
   * 1. VMA 开头；
   * 2. VMA 结尾；
   * 3. 整个 VMA。
   *
   * 不要求在中间打洞。
   */
  if(addr != old_addr && end != old_end)
    return -1;

  /*
   * 记录当前文件长度。
   *
   * mmap 的长度可能大于文件长度，写回时不能把文件
   * 扩展到整个 mmap 区域的长度。
   */
  ilock(vma->file->ip);
  uint64 file_size = vma->file->ip->size;
  iunlock(vma->file->ip);

  uint64 page_start = PGROUNDDOWN(addr);
  uint64 page_end = PGROUNDUP(end);

  for(uint64 va = page_start;
      va < page_end;
      va += PGSIZE){

    pte_t *pte = walk(p->pagetable, va, 0);

    /*
     * mmap 使用延迟分配。
     * 页面从未访问时，可能没有有效 PTE。
     */
    if(pte == 0 || (*pte & PTE_V) == 0)
      continue;

    /*
     * MAP_SHARED 页面在解除映射之前写回文件。
     */
    if(vma->flags & MAP_SHARED){
      uint64 write_start = va;
      uint64 write_end = va + PGSIZE;

      // 限制在本次 munmap 的范围中。
      if(write_start < addr)
        write_start = addr;

      if(write_end > end)
        write_end = end;

      // 限制在原始 VMA 范围中。
      if(write_end > old_end)
        write_end = old_end;

      if(write_start < write_end){
        /*
         * 当前内存位置对应的文件偏移。
         */
        uint64 file_offset =
            old_offset + (write_start - old_addr);

        /*
         * 如果这个位置已经超过文件末尾，
         * 就不能写回，否则会错误扩展文件。
         */
        if(file_offset < file_size){
          uint64 write_length =
              write_end - write_start;

          /*
           * 限制写入长度，不能超过文件剩余部分。
           */
          uint64 file_remaining =
              file_size - file_offset;

          if(write_length > file_remaining)
            write_length = file_remaining;

          if(write_length > 0){
            if(mmap_writeback(vma->file,
                              write_start,
                              file_offset,
                              write_length) < 0){
              return -1;
            }
          }
        }
      }
    }

    /*
     * 必须先写回，再删除页表映射和释放物理页。
     */
    uvmunmap(p->pagetable, va, 1, 1);
  }

  /*
   * 根据解除映射的位置更新 VMA。
   */
  if(addr == old_addr && end == old_end){
    // 整个 VMA 被解除。
    fileclose(vma->file);
    memset(vma, 0, sizeof(*vma));

  } else if(addr == old_addr){
    // 解除 VMA 开头。
    vma->addr = end;
    vma->length = old_end - end;
    vma->offset =
        old_offset + (end - old_addr);

  } else if(end == old_end){
    // 解除 VMA 结尾。
    vma->length = addr - old_addr;
  }

  return 0;
}