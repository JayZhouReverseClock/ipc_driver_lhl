#include "ipc_internal.h"

/*
 * Allocate contiguous page indices from the process's page bitmap.
 * Returns the starting page index on success, or negative error code on failure.
 */
int ipc_alloc_pages(struct ipc_proc *proc, int count)
{
    int start_index = -1;
    int i, j;
    unsigned long flags;

    if (count <= 0 || count > IPC_MAX_PAGES)
        return -EINVAL;

    spin_lock_irqsave(&proc->bitmap_lock, flags);

    /* Search for 'count' consecutive free bits (0 represents free) */
    for (i = 0; i <= IPC_MAX_PAGES - count; i++) {
        bool found = true;
        for (j = 0; j < count; j++) {
            if (test_bit(i + j, proc->bitmap)) {
                found = false;
                break;
            }
        }
        if (found) {
            start_index = i;
            break;
        }
    }

    /* If found, mark those pages as allocated (set to 1) */
    if (start_index != -1) {
        for (j = 0; j < count; j++) {
            set_bit(start_index + j, proc->bitmap);
        }
    }

    spin_unlock_irqrestore(&proc->bitmap_lock, flags);

    if (start_index == -1)
        return -ENOMEM;

    return start_index;
}

/*
 * Free page indices in the process's page bitmap.
 */
void ipc_free_pages(struct ipc_proc *proc, int start_index, int count)
{
    int j;
    unsigned long flags;

    if (start_index < 0 || count <= 0 || start_index + count > IPC_MAX_PAGES)
        return;

    spin_lock_irqsave(&proc->bitmap_lock, flags);
    for (j = 0; j < count; j++) {
        clear_bit(start_index + j, proc->bitmap);
    }
    spin_unlock_irqrestore(&proc->bitmap_lock, flags);
}

/*
 * Clean up the allocated physical pages and kernel virtual mappings.
 */
void ipc_cleanup_memory(struct ipc_proc *proc)
{
    int i;

    /* Unmap from kernel virtual space first */
    if (proc->kernel_vaddr) {
        vunmap(proc->kernel_vaddr);
        proc->kernel_vaddr = NULL;
    }

    /* Free all physical pages */
    for (i = 0; i < IPC_MAX_PAGES; i++) {
        if (proc->pages[i]) {
            __free_page(proc->pages[i]);
            proc->pages[i] = NULL;
        }
    }

    /* Clear the entire allocation bitmap */
    bitmap_zero(proc->bitmap, IPC_MAX_PAGES);
}
