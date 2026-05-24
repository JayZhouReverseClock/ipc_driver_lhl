#include "ipc_internal.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Lixiang");
MODULE_DESCRIPTION("One-Copy IPC Driver with O(1) Routing");
MODULE_VERSION("1.0");

static int major_num;
static struct class *ipc_class = NULL;
static struct device *ipc_device = NULL;
static struct cdev ipc_cdev;

/* Thread management helpers */
struct ipc_thread *ipc_get_current_thread(struct ipc_proc *proc)
{
    struct ipc_thread *t;
    unsigned long flags;

    spin_lock_irqsave(&proc->thread_lock, flags);
    list_for_each_entry(t, &proc->thread_list, thread_entry) {
        if (t->tid == current->pid) {
            spin_unlock_irqrestore(&proc->thread_lock, flags);
            return t;
        }
    }

    /* Thread not found, allocate a new one (use GFP_ATOMIC under spinlock) */
    t = kzalloc(sizeof(*t), GFP_ATOMIC);
    if (!t) {
        spin_unlock_irqrestore(&proc->thread_lock, flags);
        return NULL;
    }

    t->tid = current->pid;
    t->proc = proc;
    init_waitqueue_head(&t->wait_queue);
    t->reply_page_index = -1;
    t->reply_size = 0;
    t->has_reply = false;

    list_add(&t->thread_entry, &proc->thread_list);
    spin_unlock_irqrestore(&proc->thread_lock, flags);

    return t;
}

void ipc_cleanup_threads(struct ipc_proc *proc)
{
    struct ipc_thread *t, *tmp;
    unsigned long flags;

    spin_lock_irqsave(&proc->thread_lock, flags);
    list_for_each_entry_safe(t, tmp, &proc->thread_list, thread_entry) {
        list_del(&t->thread_entry);
        kfree(t);
    }
    spin_unlock_irqrestore(&proc->thread_lock, flags);
}

/* File operations */
static int ipc_open(struct inode *inode, struct file *file)
{
    struct ipc_proc *proc;

    proc = kzalloc(sizeof(*proc), GFP_KERNEL);
    if (!proc)
        return -ENOMEM;

    proc->pid = current->tgid;
    init_waitqueue_head(&proc->wait_queue);
    proc->req_head = 0;
    proc->req_tail = 0;

    spin_lock_init(&proc->bitmap_lock);
    spin_lock_init(&proc->request_lock);
    spin_lock_init(&proc->thread_lock);
    mutex_init(&proc->lock);
    INIT_LIST_HEAD(&proc->thread_list);
    INIT_LIST_HEAD(&proc->service_list);
    proc->is_backend = false;

    file->private_data = proc;
    return 0;
}

static int ipc_release(struct inode *inode, struct file *file)
{
    struct ipc_proc *proc = file->private_data;
    unsigned long flags;
    int i;

    if (!proc)
        return 0;

    /* 1. Unregister service if registered */
    ipc_unregister_proc_service(proc);

    /* 2. Clean up incoming page references from active client lists in servers */
    ipc_cleanup_client_connections(proc);

    /* 3. If backend, wake up any pending client threads with error and free memory pool */
    if (proc->is_backend) {
        spin_lock_irqsave(&proc->bitmap_lock, flags);
        for (i = 0; i < IPC_MAX_PAGES; i++) {
            struct ipc_thread *client = proc->active_clients[i];
            if (client) {
                client->reply_page_index = -1;
                client->reply_size = 0;
                client->has_reply = true;
                wake_up(&client->wait_queue);
                proc->active_clients[i] = NULL;
            }
        }
        spin_unlock_irqrestore(&proc->bitmap_lock, flags);

        ipc_cleanup_memory(proc);
    }

    /* 4. Remove all thread context mappings */
    ipc_cleanup_threads(proc);

    /* 5. Free process struct */
    kfree(proc);
    file->private_data = NULL;

    return 0;
}

static __poll_t ipc_poll(struct file *file, struct poll_table_struct *wait)
{
    struct ipc_proc *proc = file->private_data;
    __poll_t mask = 0;
    unsigned long flags;

    if (!proc)
        return 0;

    poll_wait(file, &proc->wait_queue, wait);

    spin_lock_irqsave(&proc->request_lock, flags);
    if (proc->req_head != proc->req_tail) {
        mask |= EPOLLIN | EPOLLRDNORM;
    }
    spin_unlock_irqrestore(&proc->request_lock, flags);

    return mask;
}

extern long ipc_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
extern int ipc_mmap(struct file *file, struct vm_area_struct *vma);

static const struct file_operations ipc_fops = {
    .owner          = THIS_MODULE,
    .open           = ipc_open,
    .release        = ipc_release,
    .unlocked_ioctl = ipc_ioctl,
    .compat_ioctl   = ipc_ioctl,
    .mmap           = ipc_mmap,
    .poll           = ipc_poll,
};

static int __init ipc_init(void)
{
    dev_t dev;
    int ret;

    /* Initialize service registry first */
    ipc_service_init();

    /* Request device number dynamically */
    ret = alloc_chrdev_region(&dev, 0, 1, DEVICE_NAME);
    if (ret < 0) {
        pr_err("lhl_ipc: Failed to allocate chrdev region\n");
        goto err_chrdev;
    }
    major_num = MAJOR(dev);

    /* Initialize and add character device */
    cdev_init(&ipc_cdev, &ipc_fops);
    ipc_cdev.owner = THIS_MODULE;
    ret = cdev_add(&ipc_cdev, dev, 1);
    if (ret < 0) {
        pr_err("lhl_ipc: Failed to add cdev\n");
        goto err_cdev;
    }

    /* Create class */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    ipc_class = class_create(CLASS_NAME);
#else
    ipc_class = class_create(THIS_MODULE, CLASS_NAME);
#endif
    if (IS_ERR(ipc_class)) {
        pr_err("lhl_ipc: Failed to create device class\n");
        ret = PTR_ERR(ipc_class);
        goto err_class;
    }

    /* Create device node /dev/lhl_ipc */
    ipc_device = device_create(ipc_class, NULL, dev, NULL, DEVICE_NAME);
    if (IS_ERR(ipc_device)) {
        pr_err("lhl_ipc: Failed to create device\n");
        ret = PTR_ERR(ipc_device);
        goto err_device;
    }

    pr_info("lhl_ipc: Module loaded successfully, major=%d\n", major_num);
    return 0;

err_device:
    class_destroy(ipc_class);
err_class:
    cdev_del(&ipc_cdev);
err_cdev:
    unregister_chrdev_region(MKDEV(major_num, 0), 1);
err_chrdev:
    ipc_service_cleanup();
    return ret;
}

static void __exit ipc_exit(void)
{
    device_destroy(ipc_class, MKDEV(major_num, 0));
    class_destroy(ipc_class);
    cdev_del(&ipc_cdev);
    unregister_chrdev_region(MKDEV(major_num, 0), 1);
    ipc_service_cleanup();
    pr_info("lhl_ipc: Module unloaded successfully\n");
}

module_init(ipc_init);
module_exit(ipc_exit);
