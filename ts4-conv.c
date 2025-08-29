#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <err.h>
#include <fcntl.h>
#include <sys/stat.h>

const uint64_t elem_size = 8;

// Usage: ts4 <filename>
int main(int argc, char **argv) {
	double accum_time = 0;
	double accum_data = 0;
	if (argc != 2)
		err(1, "Usage: ts4 <filename>");
	int fd = open(argv[1], O_RDONLY);
	if (fd == -1)
		err(1, "Failed to open %s", argv[1]);
	struct statx sx;
	if (statx(fd, "", AT_EMPTY_PATH, STATX_SIZE, &sx) == -1)
		err(1, "Failed to stat");
	uint64_t elems = sx.stx_size/elem_size;
	for (int i = 0; i < elems; ++i) {
		double next;
		read(fd, &next, sizeof(next));
		//double speed = 256.0 / next;
		printf("%f %f\n", accum_time, accum_data);
		accum_time+=next;
		accum_data+=256.0;
	}
}
