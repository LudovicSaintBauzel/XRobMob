/* test_kgpio.c — Programme userspace pour tester le module kgpio
 *
 * Compilation :
 *   gcc -Wall -O2 test_kgpio.c -o test_kgpio
 *
 * Usage :
 *   ./test_kgpio          # lit en boucle le compteur via ioctl
 *   ./test_kgpio reset    # remet a zero puis lit
 */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "kgpio_ioctl.h"

#define DEVICE_PATH "/dev/kgpio0"

int main(int argc, char *argv[])
{
	int fd, count;

	fd = open(DEVICE_PATH, O_RDONLY);
	if (fd < 0) {
		perror("open " DEVICE_PATH);
		return 1;
	}

	if (argc > 1 && strcmp(argv[1], "reset") == 0) {
		if (ioctl(fd, KGPIO_IOC_RESET) < 0) {
			perror("ioctl KGPIO_IOC_RESET");
			close(fd);
			return 1;
		}
		printf("Compteur remis a zero.\n");
	}

	printf("Lecture du compteur (Ctrl+C pour arreter) :\n");
	for (;;) {
		if (ioctl(fd, KGPIO_IOC_GET_COUNT, &count) < 0) {
			perror("ioctl KGPIO_IOC_GET_COUNT");
			break;
		}
		printf("\rCompteur encodeur: %d    ", count);
		fflush(stdout);
		usleep(100000); /* 100 ms */
	}

	close(fd);
	return 0;
}
