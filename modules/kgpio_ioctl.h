/* kgpio_ioctl.h — Definitions ioctl partagees entre le module et l'userspace */

#ifndef KGPIO_IOCTL_H
#define KGPIO_IOCTL_H

#include <linux/ioctl.h>

#define KGPIO_IOC_MAGIC      'K'
#define KGPIO_IOC_GET_COUNT  _IOR(KGPIO_IOC_MAGIC, 0, int)
#define KGPIO_IOC_RESET      _IO(KGPIO_IOC_MAGIC, 1)

#endif /* KGPIO_IOCTL_H */
