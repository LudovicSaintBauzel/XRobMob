// chardev.c — Module noyau Linux : char device simple
//
// Cree /dev/chardev0 automatiquement via device class.
// Lecture : retourne un compteur d'acces.
// Ecriture : stocke un message (max 255 octets) dans un buffer interne.
//
// Usage :
//   sudo insmod chardev.ko
//   echo "hello" > /dev/chardev0
//   cat /dev/chardev0
//   sudo rmmod chardev

#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

#define DEVICE_NAME "chardev0"
#define CLASS_NAME  "chardev"
#define BUF_SIZE    256

MODULE_LICENSE("GPL");
MODULE_AUTHOR("rpi-danse");
MODULE_DESCRIPTION("Char device simple pour Raspberry Pi");
MODULE_VERSION("1.0");

static int            major_number;
static struct class  *chardev_class;
static struct device *chardev_device;
static struct cdev    chardev_cdev;

static DEFINE_MUTEX(chardev_mutex);
static char   message[BUF_SIZE];
static size_t message_len;
static int    open_count;

static int     dev_open(struct inode *inodep, struct file *filep);
static int     dev_release(struct inode *inodep, struct file *filep);
static ssize_t dev_read(struct file *filep, char __user *buf, size_t len, loff_t *offset);
static ssize_t dev_write(struct file *filep, const char __user *buf, size_t len, loff_t *offset);

static const struct file_operations fops = {
	.owner   = THIS_MODULE,
	.open    = dev_open,
	.release = dev_release,
	.read    = dev_read,
	.write   = dev_write,
};

static int dev_open(struct inode *inodep, struct file *filep)
{
	if (!mutex_trylock(&chardev_mutex)) {
		pr_warn("chardev: device deja ouvert par un autre processus\n");
		return -EBUSY;
	}
	open_count++;
	pr_info("chardev: ouverture #%d\n", open_count);
	return 0;
}

static int dev_release(struct inode *inodep, struct file *filep)
{
	mutex_unlock(&chardev_mutex);
	pr_info("chardev: fermeture\n");
	return 0;
}

static ssize_t dev_read(struct file *filep, char __user *buf, size_t len, loff_t *offset)
{
	size_t to_copy;
	ssize_t not_copied;

	if (*offset >= (loff_t)message_len)
		return 0;

	to_copy = min(len, message_len - (size_t)*offset);
	not_copied = copy_to_user(buf, message + *offset, to_copy);
	if (not_copied)
		return -EFAULT;

	*offset += to_copy;
	pr_info("chardev: lu %zu octets\n", to_copy);
	return (ssize_t)to_copy;
}

static ssize_t dev_write(struct file *filep, const char __user *buf, size_t len, loff_t *offset)
{
	size_t to_copy;

	to_copy = min(len, (size_t)(BUF_SIZE - 1));
	if (copy_from_user(message, buf, to_copy))
		return -EFAULT;

	message[to_copy] = '\0';
	message_len = to_copy;
	pr_info("chardev: ecrit %zu octets\n", to_copy);
	return (ssize_t)to_copy;
}

static int __init chardev_init(void)
{
	dev_t dev_num;
	int ret;

	ret = alloc_chrdev_region(&dev_num, 0, 1, DEVICE_NAME);
	if (ret < 0) {
		pr_err("chardev: echec alloc_chrdev_region\n");
		return ret;
	}
	major_number = MAJOR(dev_num);

	cdev_init(&chardev_cdev, &fops);
	chardev_cdev.owner = THIS_MODULE;
	ret = cdev_add(&chardev_cdev, dev_num, 1);
	if (ret < 0) {
		pr_err("chardev: echec cdev_add\n");
		goto err_cdev;
	}

	chardev_class = class_create(CLASS_NAME);
	if (IS_ERR(chardev_class)) {
		pr_err("chardev: echec class_create\n");
		ret = PTR_ERR(chardev_class);
		goto err_class;
	}

	chardev_device = device_create(chardev_class, NULL, dev_num, NULL, DEVICE_NAME);
	if (IS_ERR(chardev_device)) {
		pr_err("chardev: echec device_create\n");
		ret = PTR_ERR(chardev_device);
		goto err_device;
	}

	message_len = 0;
	open_count = 0;
	pr_info("chardev: module charge, major=%d\n", major_number);
	return 0;

err_device:
	class_destroy(chardev_class);
err_class:
	cdev_del(&chardev_cdev);
err_cdev:
	unregister_chrdev_region(dev_num, 1);
	return ret;
}

static void __exit chardev_exit(void)
{
	dev_t dev_num = MKDEV(major_number, 0);

	device_destroy(chardev_class, dev_num);
	class_destroy(chardev_class);
	cdev_del(&chardev_cdev);
	unregister_chrdev_region(dev_num, 1);
	pr_info("chardev: module decharge\n");
}

module_init(chardev_init);
module_exit(chardev_exit);
