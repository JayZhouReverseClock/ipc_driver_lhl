#include "ipc_internal.h"

int ipc_mmap(struct file *file, struct vm_area_struct *vma)
{
    struct ipc_proc *proc = file->private_data;
    size_t size = vma->vm_end - vma->vm_start;
    int i, ret = 0;

    if (!proc)
        return -EINVAL;

    /* Verify size is exactly 1MB */
    if (size != IPC_MAX_PAGES * PAGE_SIZE) {
        pr_err("lhl_ipc: mmap size must be exactly 1MB (got %lu bytes)\n", (unsigned long)size);
        return -EINVAL;
    }

    /* Only MAP_SHARED is allowed since we share it with the kernel */
    if (!(vma->vm_flags & VM_SHARED)) {
        pr_err("lhl_ipc: mmap must be MAP_SHARED\n");
        return -EINVAL;
    }

    mutex_lock(&proc->lock);

    /* Already initialized as backend? */
    if (proc->is_backend) {
        pr_err("lhl_ipc: Process already mapped memory\n");
        ret = -EBUSY;
        goto out_unlock;
    }

    /* 1. Allocate 256 physical pages */
    for (i = 0; i < IPC_MAX_PAGES; i++) {
        proc->pages[i] = alloc_page(GFP_KERNEL | __GFP_ZERO);
        if (!proc->pages[i]) {
            pr_err("lhl_ipc: Failed to allocate physical page %d\n", i);
            ret = -ENOMEM;
            goto err_alloc;
        }
    }

    /* 2. Map pages to a contiguous kernel virtual address space */
    proc->kernel_vaddr = vmap(proc->pages, IPC_MAX_PAGES, VM_MAP, PAGE_KERNEL);
    if (!proc->kernel_vaddr) {
        pr_err("lhl_ipc: vmap failed\n");
        ret = -ENOMEM;
        goto err_alloc;
    }

    /* 3. Insert pages into user VMA */
    vma->vm_flags |= VM_MIXEDMAP | VM_DONTEXPAND | VM_DONTDUMP;
    for (i = 0; i < IPC_MAX_PAGES; i++) {
        ret = vm_insert_page(vma, vma->vm_start + i * PAGE_SIZE, proc->pages[i]);
        if (ret < 0) {
            pr_err("lhl_ipc: vm_insert_page failed at index %d, err=%d\n", i, ret);
            goto err_insert;
        }
    }

    proc->is_backend = true;
    mutex_unlock(&proc->lock);
    return 0;

err_insert:
    vunmap(proc->kernel_vaddr);
    proc->kernel_vaddr = NULL;
err_alloc:
    for (i = 0; i < IPC_MAX_PAGES; i++) {
        if (proc->pages[i]) {
            __free_page(proc->pages[i]);
            proc->pages[i] = NULL;
        }
    }
out_unlock:
    mutex_unlock(&proc->lock);
    return ret;
}
