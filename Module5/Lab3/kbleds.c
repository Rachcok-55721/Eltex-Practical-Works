#include <linux/module.h>
#include <linux/init.h>
#include <linux/tty.h>
#include <linux/tty_driver.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <linux/console.h>
#include <linux/console_struct.h>
#include <linux/vt_kern.h>
#include <linux/workqueue.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/mutex.h>

#define BLINK_DELAY (HZ / 5)
#define ALL_LEDS_ON 0x07
#define RESTORE_LEDS 0xFF

static struct kobject *example_kobject;
static struct delayed_work my_work;
static struct tty_struct *my_tty;

static unsigned int test;
static bool kbledstatus;

static DEFINE_MUTEX(led_mutex);

// Управление светодиодами через ioctl
static int set_leds(unsigned int mask)
{
    if (!my_tty || !my_tty->ops ||
        !my_tty->ops->ioctl)
        return -ENODEV;

    return my_tty->ops->ioctl(my_tty,
                             KDSETLED, mask);
}

// Периодическое мигание светодиодов
static void my_work_func(struct work_struct *work)
{
    int ret;

    mutex_lock(&led_mutex);

    if (test == 0) {
        kbledstatus = false;
    } else {
        kbledstatus = !kbledstatus;
    }

    ret = set_leds(kbledstatus ? test : 0);

    if (ret)
        pr_warn_ratelimited(
            "kbleds: ioctl error %d\n", ret);

    mutex_unlock(&led_mutex);

    schedule_delayed_work(&my_work, BLINK_DELAY);
}

// Чтение текущей маски через sysfs
static ssize_t foo_show(struct kobject *kobj,
                        struct kobj_attribute *attr,
                        char *buf)
{
    unsigned int value;

    mutex_lock(&led_mutex);
    value = test;
    mutex_unlock(&led_mutex);

    return sysfs_emit(buf, "%u\n", value);
}

// Изменение маски через sysfs
static ssize_t foo_store(struct kobject *kobj,
                         struct kobj_attribute *attr,
                         const char *buf, size_t count)
{
    unsigned int value;
    int ret;

    ret = kstrtouint(buf, 10, &value);

    if (ret)
        return ret;

    if (value > ALL_LEDS_ON)
        return -EINVAL;

    mutex_lock(&led_mutex);

    ret = set_leds(value);

    if (!ret) {
        test = value;
        kbledstatus = value != 0;
    }

    mutex_unlock(&led_mutex);

    if (ret)
        return ret;

    return count;
}

static struct kobj_attribute foo_attribute =
    __ATTR(test, 0660, foo_show, foo_store);

// Загрузка модуля
static int __init kbleds_init(void)
{
    int ret;

    console_lock();

    if (fg_console < MAX_NR_CONSOLES &&
        vc_cons[fg_console].d) {
        my_tty = tty_port_tty_get(
            &vc_cons[fg_console].d->port);
    }

    console_unlock();

    if (!my_tty)
        return -ENODEV;

    ret = set_leds(0);

    if (ret)
        goto err_tty;

    INIT_DELAYED_WORK(&my_work, my_work_func);

    example_kobject =
        kobject_create_and_add("systest", kernel_kobj);

    if (!example_kobject) {
        ret = -ENOMEM;
        goto err_leds;
    }

    ret = sysfs_create_file(example_kobject,
                            &foo_attribute.attr);

    if (ret)
        goto err_kobject;

    schedule_delayed_work(&my_work, BLINK_DELAY);

    pr_info("kbleds: module loaded\n");

    return 0;

err_kobject:
    kobject_put(example_kobject);

err_leds:
    set_leds(RESTORE_LEDS);

err_tty:
    tty_kref_put(my_tty);

    return ret;
}

// Выгрузка модуля
static void __exit kbleds_cleanup(void)
{
    sysfs_remove_file(example_kobject,
                      &foo_attribute.attr);

    cancel_delayed_work_sync(&my_work);

    set_leds(RESTORE_LEDS);

    kobject_put(example_kobject);

    tty_kref_put(my_tty);

    pr_info("kbleds: module unloaded\n");
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Egor Kiselev");
MODULE_DESCRIPTION("Keyboard LED control via ioctl and sysfs");
MODULE_VERSION("1.0");

module_init(kbleds_init);
module_exit(kbleds_cleanup);
