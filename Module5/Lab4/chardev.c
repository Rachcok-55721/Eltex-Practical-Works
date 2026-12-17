#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/atomic.h>
#include <linux/mutex.h>

#define SUCCESS 0
#define DEVICE_NAME "chardev"
#define BUF_LEN 80

enum {
    CDEV_NOT_USED = 0,
    CDEV_EXCLUSIVE_OPEN = 1,
};

static int major;
static atomic_t already_open =
    ATOMIC_INIT(CDEV_NOT_USED);

static char msg[BUF_LEN] = "Hello world!\n";
static size_t msg_len = sizeof("Hello world!\n") - 1;
static struct class *cls;
static DEFINE_MUTEX(device_mutex);

// Открытие устройства
static int device_open(struct inode *inode,
                       struct file *file)
{
    if (atomic_cmpxchg(&already_open,
                      CDEV_NOT_USED,
                      CDEV_EXCLUSIVE_OPEN))
        return -EBUSY;

    return SUCCESS;
}

// Закрытие устройства
static int device_release(struct inode *inode,
                          struct file *file)
{
    atomic_set(&already_open, CDEV_NOT_USED);
    return SUCCESS;
}

// Чтение данных из устройства
static ssize_t device_read(struct file *filp,
                           char __user *buffer,
                           size_t length,
                           loff_t *offset)
{
    ssize_t ret;

    if (mutex_lock_interruptible(&device_mutex))
        return -ERESTARTSYS;

    ret = simple_read_from_buffer(buffer, length,
                                  offset, msg, msg_len);

    mutex_unlock(&device_mutex);

    return ret;
}

// Запись данных в устройство
static ssize_t device_write(struct file *filp,
                            const char __user *buff,
                            size_t len,
                            loff_t *off)
{
    char temp[BUF_LEN];

    if (len == 0)
        return 0;

    if (len >= BUF_LEN)
        return -E2BIG;

    if (copy_from_user(temp, buff, len))
        return -EFAULT;

    temp[len] = '\0';

    if (mutex_lock_interruptible(&device_mutex))
        return -ERESTARTSYS;

    memcpy(msg, temp, len + 1);
    msg_len = len;
    *off = 0;

    mutex_unlock(&device_mutex);

    return len;
}

// Обработчики файловых операций
static const struct file_operations chardev_fops = {
    .owner = THIS_MODULE,
    .read = device_read,
    .write = device_write,
    .open = device_open,
    .release = device_release,
};

// Загрузка модуля
static int __init chardev_init(void)
{
    struct device *dev;
    int ret;

    major = register_chrdev(0, DEVICE_NAME,
                            &chardev_fops);

    if (major < 0) {
        pr_err("Registering char device failed: %d\n",
               major);
        return major;
    }

    cls = class_create(DEVICE_NAME);

    if (IS_ERR(cls)) {
        ret = PTR_ERR(cls);
        goto err_chrdev;
    }

    dev = device_create(cls, NULL,
                        MKDEV(major, 0),
                        NULL, DEVICE_NAME);

    if (IS_ERR(dev)) {
        ret = PTR_ERR(dev);
        goto err_class;
    }

    pr_info("Assigned major number: %d\n", major);
    pr_info("Device created on /dev/%s\n", DEVICE_NAME);

    return SUCCESS;

err_class:
    class_destroy(cls);

err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);
    return ret;
}

// Выгрузка модуля
static void __exit chardev_exit(void)
{
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    pr_info("Chardev module unloaded.\n");
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Egor Kiselev");
MODULE_DESCRIPTION("Userspace communication via chardev");
MODULE_VERSION("1.0");

module_init(chardev_init);
module_exit(chardev_exit);
