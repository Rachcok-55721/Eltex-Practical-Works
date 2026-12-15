#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>

MODULE_LICENSE("Egor Educational License");
MODULE_AUTHOR("Egor Kiselev");
MODULE_DESCRIPTION("My first Linux kernel module");
MODULE_VERSION("1.0");

// Загрузка модуля
static int __init hello_init(void)
{
    printk(KERN_INFO "Hello World! Module loaded.\n");
    return 0;
}

// Выгрузка модуля
static void __exit hello_cleanup(void)
{
    printk(KERN_INFO "Goodbye World! Module unloaded.\n");
}

module_init(hello_init);
module_exit(hello_cleanup);
