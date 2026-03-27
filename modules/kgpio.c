/* kgpio.c — Module noyau Linux : decodeur quadrature sur GPIO 18/19
 *
 * Cree /dev/kgpio0 automatiquement.
 *   read()  : retourne la position du codeur en ASCII (ex: "1234\n")
 *   ioctl() : KGPIO_IOC_GET_COUNT  -> lire le compteur (int32)
 *             KGPIO_IOC_RESET      -> remettre le compteur a zero
 *
 * Decodage quadrature identique a encoder_asservpi : table QDEC 4x4.
 * Les interruptions sur les deux voies (front montant + descendant)
 * mettent a jour le compteur de maniere atomique.
 *
 * Usage :
 *   sudo insmod kgpio.ko
 *   cat /dev/kgpio0
 *   sudo rmmod kgpio
 *
 * Parametres module (optionnels) :
 *   sudo insmod kgpio.ko gpio_a=19 gpio_b=18
 */

#include <linux/atomic.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/ioctl.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#define DEVICE_NAME "kgpio0"
#define CLASS_NAME  "kgpio"

/* ── ioctl definitions ──────────────────────────────────────────────── */
#define KGPIO_IOC_MAGIC  'K'
#define KGPIO_IOC_GET_COUNT  _IOR(KGPIO_IOC_MAGIC, 0, int)
#define KGPIO_IOC_RESET      _IO(KGPIO_IOC_MAGIC, 1)

MODULE_LICENSE("GPL");
MODULE_AUTHOR("rpi-danse");
MODULE_DESCRIPTION("Decodeur quadrature GPIO → char device (/dev/kgpio0)");
MODULE_VERSION("1.0");

/* ── Parametres module ──────────────────────────────────────────────── */
static unsigned int gpio_a = 19;
static unsigned int gpio_b = 18;
module_param(gpio_a, uint, 0444);
MODULE_PARM_DESC(gpio_a, "Numero BCM de la voie A (defaut: 19)");
module_param(gpio_b, uint, 0444);
MODULE_PARM_DESC(gpio_b, "Numero BCM de la voie B (defaut: 18)");

/* ── Table de decodage quadrature ───────────────────────────────────── */
/*  Index = (ancien_etat << 2) | nouveau_etat
 *  Etat = (A << 1) | B
 *  Valeurs : 0 = pas de changement, +1 = avant, -1 = arriere           */
static const s8 qdec_table[16] = {
	 0, -1,  1,  0,
	 1,  0,  0, -1,
	-1,  0,  0,  1,
	 0,  1, -1,  0,
};

/* ── Etat global ────────────────────────────────────────────────────── */
static atomic_t   encoder_count = ATOMIC_INIT(0);
static u8         last_state;
static spinlock_t state_lock;

static int            major_number;
static struct class  *kgpio_class;
static struct device *kgpio_device;
static struct cdev    kgpio_cdev;

static int irq_a = -1;
static int irq_b = -1;
static bool gpio_a_requested;
static bool gpio_b_requested;

/* ── IRQ handler ────────────────────────────────────────────────────── */
static irqreturn_t encoder_irq(int irq, void *dev_id)
{
	unsigned long flags;
	u8 a_val, b_val, new_state, idx;

	a_val = gpio_get_value(gpio_a) ? 1 : 0;
	b_val = gpio_get_value(gpio_b) ? 1 : 0;
	new_state = (a_val << 1) | b_val;

	spin_lock_irqsave(&state_lock, flags);
	idx = (last_state << 2) | new_state;
	atomic_add(qdec_table[idx], &encoder_count);
	last_state = new_state;
	spin_unlock_irqrestore(&state_lock, flags);

	return IRQ_HANDLED;
}

/* ── File operations ────────────────────────────────────────────────── */
static int dev_open(struct inode *inodep, struct file *filep)
{
	return 0;
}

static int dev_release(struct inode *inodep, struct file *filep)
{
	return 0;
}

static ssize_t dev_read(struct file *filep, char __user *buf,
			size_t len, loff_t *offset)
{
	char tmp[16];
	int count_val;
	size_t tmp_len, to_copy;

	count_val = atomic_read(&encoder_count);
	tmp_len = snprintf(tmp, sizeof(tmp), "%d\n", count_val);

	if (*offset >= (loff_t)tmp_len)
		return 0;

	to_copy = min(len, tmp_len - (size_t)*offset);
	if (copy_to_user(buf, tmp + *offset, to_copy))
		return -EFAULT;

	*offset += to_copy;
	return (ssize_t)to_copy;
}

static long dev_ioctl(struct file *filep, unsigned int cmd, unsigned long arg)
{
	int count_val;

	switch (cmd) {
	case KGPIO_IOC_GET_COUNT:
		count_val = atomic_read(&encoder_count);
		if (copy_to_user((int __user *)arg, &count_val, sizeof(count_val)))
			return -EFAULT;
		return 0;

	case KGPIO_IOC_RESET:
		atomic_set(&encoder_count, 0);
		pr_info("kgpio: compteur remis a zero\n");
		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations fops = {
	.owner          = THIS_MODULE,
	.open           = dev_open,
	.release        = dev_release,
	.read           = dev_read,
	.unlocked_ioctl = dev_ioctl,
};

/* ── Init / Exit ────────────────────────────────────────────────────── */
static int __init kgpio_init(void)
{
	dev_t dev_num;
	int ret;
	u8 a_val, b_val;

	spin_lock_init(&state_lock);

	/* Allouer le char device */
	ret = alloc_chrdev_region(&dev_num, 0, 1, DEVICE_NAME);
	if (ret < 0) {
		pr_err("kgpio: echec alloc_chrdev_region\n");
		return ret;
	}
	major_number = MAJOR(dev_num);

	cdev_init(&kgpio_cdev, &fops);
	kgpio_cdev.owner = THIS_MODULE;
	ret = cdev_add(&kgpio_cdev, dev_num, 1);
	if (ret < 0)
		goto err_cdev;

	kgpio_class = class_create(CLASS_NAME);
	if (IS_ERR(kgpio_class)) {
		ret = PTR_ERR(kgpio_class);
		goto err_class;
	}

	kgpio_device = device_create(kgpio_class, NULL, dev_num, NULL, DEVICE_NAME);
	if (IS_ERR(kgpio_device)) {
		ret = PTR_ERR(kgpio_device);
		goto err_device;
	}

	/* Demander les GPIO */
	ret = gpio_request(gpio_a, "kgpio_enc_a");
	if (ret < 0) {
		pr_err("kgpio: echec a gpio_request(%u)\n", gpio_a);
		goto err_gpio_a;
	}
	gpio_a_requested = true;
	gpio_direction_input(gpio_a);

	ret = gpio_request(gpio_b, "kgpio_enc_b");
	if (ret < 0) {
		pr_err("kgpio: echec b gpio_request(%u)\n", gpio_b);
		goto err_gpio_b;
	}
	gpio_b_requested = true;
	gpio_direction_input(gpio_b);

	/* Lire l'etat initial */
	a_val = gpio_get_value(gpio_a) ? 1 : 0;
	b_val = gpio_get_value(gpio_b) ? 1 : 0;
	last_state = (a_val << 1) | b_val;
	atomic_set(&encoder_count, 0);

	/* Installer les IRQ sur les deux voies */
	irq_a = gpio_to_irq(gpio_a);
	if (irq_a < 0) {
		pr_err("kgpio: echec gpio_to_irq(%u)\n", gpio_a);
		ret = irq_a;
		goto err_irq_a;
	}
	ret = request_irq(irq_a, encoder_irq,
			  IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
			  "kgpio_enc_a", NULL);
	if (ret < 0) {
		pr_err("kgpio: echec request_irq voie A\n");
		goto err_irq_a;
	}

	irq_b = gpio_to_irq(gpio_b);
	if (irq_b < 0) {
		pr_err("kgpio: echec gpio_to_irq(%u)\n", gpio_b);
		ret = irq_b;
		goto err_irq_b;
	}
	ret = request_irq(irq_b, encoder_irq,
			  IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
			  "kgpio_enc_b", NULL);
	if (ret < 0) {
		pr_err("kgpio: echec request_irq voie B\n");
		goto err_irq_b;
	}

	pr_info("kgpio: module charge, GPIO A=%u B=%u, major=%d\n",
		gpio_a, gpio_b, major_number);
	return 0;

err_irq_b:
	free_irq(irq_a, NULL);
err_irq_a:
	gpio_free(gpio_b);
	gpio_b_requested = false;
err_gpio_b:
	gpio_free(gpio_a);
	gpio_a_requested = false;
err_gpio_a:
	device_destroy(kgpio_class, dev_num);
err_device:
	class_destroy(kgpio_class);
err_class:
	cdev_del(&kgpio_cdev);
err_cdev:
	unregister_chrdev_region(dev_num, 1);
	return ret;
}

static void __exit kgpio_exit(void)
{
	dev_t dev_num = MKDEV(major_number, 0);

	if (irq_b >= 0)
		free_irq(irq_b, NULL);
	if (irq_a >= 0)
		free_irq(irq_a, NULL);
	if (gpio_b_requested)
		gpio_free(gpio_b);
	if (gpio_a_requested)
		gpio_free(gpio_a);

	device_destroy(kgpio_class, dev_num);
	class_destroy(kgpio_class);
	cdev_del(&kgpio_cdev);
	unregister_chrdev_region(dev_num, 1);

	pr_info("kgpio: module decharge, compteur final=%d\n",
		atomic_read(&encoder_count));
}

module_init(kgpio_init);
module_exit(kgpio_exit);
