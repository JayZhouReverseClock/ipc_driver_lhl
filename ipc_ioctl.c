#include "ipc_internal.h"

long ipc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct ipc_proc *proc = file->private_data;
    int ret = 0;

    if (!proc)
        return -EINVAL;

    switch (cmd) {
    case IPC_REGISTER_SERVICE: {
        struct ipc_register_args args;
        if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
            return -EFAULT;

        ret = ipc_register_service(proc, args.name, &args.handle);
        if (ret < 0)
            return ret;

        if (copy_to_user((void __user *)arg, &args, sizeof(args)))
            return -EFAULT;
        break;
    }

    case IPC_GET_HANDLE: {
        struct ipc_handle_args args;
        if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
            return -EFAULT;

        ret = ipc_get_handle(args.name, &args.handle);
        if (ret < 0)
            return ret;

        if (copy_to_user((void __user *)arg, &args, sizeof(args)))
            return -EFAULT;
        break;
    }

    case IPC_SEND_REQUEST: {
        struct ipc_send_args args;
        struct ipc_proc *server_proc;
        struct ipc_thread *current_thread;
        int page_count, page_index;
        unsigned long flags;
        int next_tail;

        if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
            return -EFAULT;

        /* Find target service process */
        server_proc = ipc_find_service_proc(args.handle);
        if (!server_proc)
            return -ENOENT;

        if (!server_proc->is_backend || !server_proc->kernel_vaddr)
            return -EPIPE;

        /* Get or create client thread structure */
        current_thread = ipc_get_current_thread(proc);
        if (!current_thread)
            return -ENOMEM;

        /* Calculate page count needed for the request data */
        if (args.size == 0 || args.size > IPC_MAX_PAGES * IPC_PAGE_SIZE)
            return -EINVAL;
        page_count = (args.size + IPC_PAGE_SIZE - 1) / IPC_PAGE_SIZE;

        /* Allocate continuous page indices from server's memory pool */
        page_index = ipc_alloc_pages(server_proc, page_count);
        if (page_index < 0)
            return page_index; /* e.g., -ENOMEM */

        /* Copy payload from client's user buffer to server's kernel mapping */
        if (copy_from_user(server_proc->kernel_vaddr + page_index * IPC_PAGE_SIZE,
                           args.data, args.size)) {
            ipc_free_pages(server_proc, page_index, page_count);
            return -EFAULT;
        }

        /* Record client thread pointer for O(1) routing */
        spin_lock_irqsave(&server_proc->bitmap_lock, flags);
        server_proc->active_clients[page_index] = current_thread;
        spin_unlock_irqrestore(&server_proc->bitmap_lock, flags);

        /* Queue the page index in server's pending ring buffer */
        spin_lock_irqsave(&server_proc->request_lock, flags);
        next_tail = (server_proc->req_tail + 1) % IPC_MAX_PAGES;
        if (next_tail == server_proc->req_head) {
            /* Ring buffer full */
            spin_unlock_irqrestore(&server_proc->request_lock, flags);
            spin_lock_irqsave(&server_proc->bitmap_lock, flags);
            server_proc->active_clients[page_index] = NULL;
            spin_unlock_irqrestore(&server_proc->bitmap_lock, flags);
            ipc_free_pages(server_proc, page_index, page_count);
            return -EBUSY;
        }

        /* Save metadata for READ_REQUEST */
        server_proc->request_sizes[page_index] = args.size;
        server_proc->request_page_counts[page_index] = page_count;
        server_proc->request_handles[page_index] = args.handle;

        server_proc->pending_reqs[server_proc->req_tail] = page_index;
        server_proc->req_tail = next_tail;
        spin_unlock_irqrestore(&server_proc->request_lock, flags);

        /* Wake up server */
        wake_up_interruptible(&server_proc->wait_queue);

        /* Block client thread waiting for synchronization reply */
        current_thread->has_reply = false;
        ret = wait_event_interruptible(current_thread->wait_queue, current_thread->has_reply);
        if (ret < 0) {
            /* Interrupted by signal, clean up routing */
            spin_lock_irqsave(&server_proc->bitmap_lock, flags);
            server_proc->active_clients[page_index] = NULL;
            spin_unlock_irqrestore(&server_proc->bitmap_lock, flags);
            ipc_free_pages(server_proc, page_index, page_count);
            return -ERESTARTSYS;
        }

        /* Read reply info */
        if (current_thread->reply_page_index < 0) {
            /* Server exited or error occurred */
            ipc_free_pages(server_proc, page_index, page_count);
            return -EPIPE;
        }

        /* Copy reply data back to user space (in Scheme A, it is in same page_index) */
        if (current_thread->reply_size > 0) {
            if (copy_to_user((void __user *)args.data,
                             server_proc->kernel_vaddr + page_index * IPC_PAGE_SIZE,
                             current_thread->reply_size)) {
                ipc_free_pages(server_proc, page_index, page_count);
                return -EFAULT;
            }
        }

        args.page_index = page_index;
        args.reply_page_index = current_thread->reply_page_index;
        args.reply_size = current_thread->reply_size;

        /* Free pages (client cleans up the pages after processing) */
        ipc_free_pages(server_proc, page_index, page_count);

        /* Copy back updated args to client */
        if (copy_to_user((void __user *)arg, &args, sizeof(args)))
            return -EFAULT;
        break;
    }

    case IPC_READ_REQUEST: {
        struct ipc_request_info info;
        unsigned long flags;
        int page_index;

        if (!proc->is_backend)
            return -EINVAL;

retry_read:
        /* Block if queue is empty */
        while (proc->req_head == proc->req_tail) {
            if (file->f_flags & O_NONBLOCK)
                return -EAGAIN;
            ret = wait_event_interruptible(proc->wait_queue, proc->req_head != proc->req_tail);
            if (ret < 0)
                return -ERESTARTSYS;
        }

        /* Dequeue from pending request ring buffer */
        spin_lock_irqsave(&proc->request_lock, flags);
        if (proc->req_head == proc->req_tail) {
            spin_unlock_irqrestore(&proc->request_lock, flags);
            goto retry_read;
        }
        page_index = proc->pending_reqs[proc->req_head];
        info.page_index = page_index;
        info.page_count = proc->request_page_counts[page_index];
        info.data_size = proc->request_sizes[page_index];
        info.handle = proc->request_handles[page_index];
        proc->req_head = (proc->req_head + 1) % IPC_MAX_PAGES;
        spin_unlock_irqrestore(&proc->request_lock, flags);

        if (copy_to_user((void __user *)arg, &info, sizeof(info)))
            return -EFAULT;
        break;
    }

    case IPC_SEND_REPLY: {
        struct ipc_reply_args args;
        struct ipc_thread *client_thread;
        unsigned long flags;

        if (!proc->is_backend)
            return -EINVAL;

        if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
            return -EFAULT;

        if (args.page_index < 0 || args.page_index >= IPC_MAX_PAGES)
            return -EINVAL;

        /* Route to client thread in O(1) */
        spin_lock_irqsave(&proc->bitmap_lock, flags);
        client_thread = proc->active_clients[args.page_index];
        proc->active_clients[args.page_index] = NULL;
        spin_unlock_irqrestore(&proc->bitmap_lock, flags);

        if (!client_thread)
            return -EINVAL; /* Client thread already exited or timed out */

        /* If reply data pointer is supplied, copy from user to same page */
        if (args.data && args.size > 0) {
            if (copy_from_user(proc->kernel_vaddr + args.page_index * IPC_PAGE_SIZE,
                               args.data, args.size)) {
                return -EFAULT;
            }
        }

        /* Wake up the client thread */
        client_thread->reply_page_index = args.page_index;
        client_thread->reply_size = args.size;
        client_thread->has_reply = true;
        wake_up_interruptible(&client_thread->wait_queue);
        break;
    }

    default:
        return -EINVAL;
    }

    return ret;
}
