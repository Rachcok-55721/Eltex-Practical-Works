#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/fs.h>

#define PROC_NAME "proc"
#define BUFFER_SIZE 256
#define PROC_MODE 0644

static size_t len;
static char *msg;
static struct proc_dir_entry *proc_entry;
static DEFINE_MUTEX(proc_mutex);

// Чтение данных из ядра
static ssize_t read_proc(struct file *filp,
                         char __user *buf,
                         size_t count,
                         loff_t *offp)
{
    ssize_t ret;

    if (mutex_lock_interruptible(&proc_mutex))
        return -ERESTARTSYS;

    ret = simple_read_from_buffer(buf, count,
                                  offp, msg, len);

    mutex_unlock(&proc_mutex);

    return ret;
}

// Запись данных в ядро
static ssize_t write_proc(struct file *filp,
                          const char __user *buf,
                          size_t count,
                          loff_t *offp)
{
    char temp[BUFFER_SIZE];

    if (count == 0)
        return 0;

    if (count >= BUFFER_SIZE)
        return -E2BIG;

    if (copy_from_user(temp, buf, count))
        return -EFAULT;

    temp[count] = '\0';

    if (mutex_lock_interruptible(&proc_mutex))
        return -ERESTARTSYS;

    memcpy(msg, temp, count + 1);
    len = count;

    mutex_unlock(&proc_mutex);

    return count;
}

// Обработчики для современных версий ядра
static const struct proc_ops proc_fops = {
    .proc_read = read_proc,
    .proc_write = write_proc,
    .proc_lseek = default_llseek,
};

// Создание виртуального файла
static int create_new_proc_entry(void)
{
    msg = kzalloc(BUFFER_SIZE, GFP_KERNEL);

    if (!msg)
        return -ENOMEM;

    proc_entry = proc_create(PROC_NAME, PROC_MODE,
                             NULL, &proc_fops);

    if (!proc_entry) {
        kfree(msg);
        return -ENOMEM;
    }

    return 0;
}

// Загрузка модуля
static int __init proc_init(void)
{
    int ret;

    ret = create_new_proc_entry();

    if (ret)
        return ret;

    printk(KERN_INFO "Proc module loaded.\n");

    return 0;
}

// Выгрузка модуля
static void __exit proc_cleanup(void)
{
    proc_remove(proc_entry);
    kfree(msg);

    printk(KERN_INFO "Proc module unloaded.\n");
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Egor Kiselev");
MODULE_DESCRIPTION("Userspace communication via procfs");
MODULE_VERSION("1.0");

module_init(proc_init);
module_exit(proc_cleanup);
