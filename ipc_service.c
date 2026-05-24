#include "ipc_internal.h"

static DEFINE_RWLOCK(service_rwlock);
static DECLARE_HASHTABLE(service_hash, 6);
static int global_handle_counter = 1;

void ipc_service_init(void)
{
    hash_init(service_hash);
}

void ipc_service_cleanup(void)
{
    struct ipc_object *obj;
    struct hlist_node *tmp;
    int bkt;
    unsigned long flags;

    write_lock_irqsave(&service_rwlock, flags);
    hash_for_each_safe(service_hash, bkt, tmp, obj, hash_node) {
        hash_del(&obj->hash_node);
        kfree(obj);
    }
    write_unlock_irqrestore(&service_rwlock, flags);
}

/*
 * Register a service name to a process, generating a handle.
 */
int ipc_register_service(struct ipc_proc *proc, const char *name, int *out_handle)
{
    struct ipc_object *obj, *new_obj;
    unsigned long flags;
    int bkt;
    bool name_exists = false;

    if (!name || name[0] == '\0' || strlen(name) >= IPC_MAX_NAME_LEN)
        return -EINVAL;

    new_obj = kzalloc(sizeof(*new_obj), GFP_KERNEL);
    if (!new_obj)
        return -ENOMEM;

    write_lock_irqsave(&service_rwlock, flags);

    /* Only check if the service name already exists (allow multiple services per process) */
    hash_for_each(service_hash, bkt, obj, hash_node) {
        if (strcmp(obj->name, name) == 0) {
            name_exists = true;
            break;
        }
    }

    if (name_exists) {
        write_unlock_irqrestore(&service_rwlock, flags);
        kfree(new_obj);
        return -EEXIST;
    }

    /* Initialize service object details */
    new_obj->handle = global_handle_counter++;
    strncpy(new_obj->name, name, IPC_MAX_NAME_LEN - 1);
    new_obj->name[IPC_MAX_NAME_LEN - 1] = '\0';
    new_obj->proc = proc;

    hash_add(service_hash, &new_obj->hash_node, new_obj->handle);
    list_add(&new_obj->proc_entry, &proc->service_list);
    *out_handle = new_obj->handle;

    write_unlock_irqrestore(&service_rwlock, flags);
    return 0;
}

/*
 * Lookup service handle by name.
 */
int ipc_get_handle(const char *name, int *out_handle)
{
    struct ipc_object *obj;
    unsigned long flags;
    int bkt;
    int ret = -ENOENT;

    if (!name || name[0] == '\0')
        return -EINVAL;

    read_lock_irqsave(&service_rwlock, flags);
    hash_for_each(service_hash, bkt, obj, hash_node) {
        if (strcmp(obj->name, name) == 0) {
            *out_handle = obj->handle;
            ret = 0;
            break;
        }
    }
    read_unlock_irqrestore(&service_rwlock, flags);
    return ret;
}

/*
 * Get the target server process structure by handle.
 */
struct ipc_proc *ipc_find_service_proc(int handle)
{
    struct ipc_object *obj;
    struct ipc_proc *proc = NULL;
    unsigned long flags;

    read_lock_irqsave(&service_rwlock, flags);
    hash_for_each_possible(service_hash, obj, hash_node, handle) {
        if (obj->handle == handle) {
            proc = obj->proc;
            break;
        }
    }
    read_unlock_irqrestore(&service_rwlock, flags);
    return proc;
}

/*
 * Remove service registration for a process.
 */
void ipc_unregister_proc_service(struct ipc_proc *proc)
{
    struct ipc_object *obj, *tmp;
    unsigned long flags;
    LIST_HEAD(to_free);

    write_lock_irqsave(&service_rwlock, flags);
    list_for_each_entry_safe(obj, tmp, &proc->service_list, proc_entry) {
        hash_del(&obj->hash_node);
        list_del(&obj->proc_entry);
        list_add(&obj->proc_entry, &to_free);
    }
    write_unlock_irqrestore(&service_rwlock, flags);

    list_for_each_entry_safe(obj, tmp, &to_free, proc_entry) {
        list_del(&obj->proc_entry);
        kfree(obj);
    }
}

/*
 * Scan all server processes to clear and release page indices allocated to
 * threads of client_proc that is being released.
 */
void ipc_cleanup_client_connections(struct ipc_proc *client_proc)
{
    struct ipc_object *obj;
    struct ipc_thread *thread;
    unsigned long flags, flags2;
    int bkt, i;

    read_lock_irqsave(&service_rwlock, flags);
    hash_for_each(service_hash, bkt, obj, hash_node) {
        struct ipc_proc *server_proc = obj->proc;
        if (!server_proc)
            continue;

        spin_lock_irqsave(&server_proc->bitmap_lock, flags2);
        for (i = 0; i < IPC_MAX_PAGES; i++) {
            thread = server_proc->active_clients[i];
            if (thread && thread->proc == client_proc) {
                server_proc->active_clients[i] = NULL;
                clear_bit(i, server_proc->bitmap);
            }
        }
        spin_unlock_irqrestore(&server_proc->bitmap_lock, flags2);
    }
    read_unlock_irqrestore(&service_rwlock, flags);
}
