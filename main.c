#define _GNU_SOURCE
#include <assert.h>
#include <err.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdatomic.h>
#include <signal.h>

#define BLKSIZE 4096
#define RANDBUFSIZE (BLKSIZE * 40)
#define RAND_SEED_BUF_INIT 42
#define RAND_SEED_DISK_WALK 69420

atomic_bool terminate_requested = false;

void sighandler(int _sig) {
	atomic_store_explicit(&terminate_requested, true, memory_order_relaxed);
}

size_t get_disk_4k_blocks(int disk_fd) {
	long ret;
	if (ioctl(disk_fd, BLKGETSIZE64, &ret) == -1) {
		err(1, "ioctl BLKGETSIZE64");
	}
	assert(ret % 4096 == 0);
	return (size_t) (ret / 4096);
}

typedef struct {
	size_t *data;
	size_t size;
	size_t capacity;
} blk_arr_t;

blk_arr_t blk_array_init() {
	const size_t DEFAULT_CAP = 512;
	void *data = malloc(DEFAULT_CAP * sizeof(size_t));
	blk_arr_t retval = {
		.data = data,
		.size = 0,
		.capacity = DEFAULT_CAP,
	};
	return retval;
}

void push_blk(blk_arr_t *arr, size_t blk) {
	/* If the disk has more than 1M bad blocks we just don't care any more */
	if (arr->size > 1000000)
		return;
	if (arr->size == arr->capacity) {
		arr->data = realloc(arr->data, arr->capacity*2);
		arr->capacity *= 2;
	}
	arr->data[arr->size] = blk;
	arr->size += 1;
}

void print_failures(blk_arr_t *failures) {
	// SIZE_MAX is 20 decimal digits maximum, +1 for the \n + 1 for the \0 at the very end
	char *errors_buf = (char*) malloc(21*failures->size + 1);
	size_t remaining = 21*failures->size + 1;
	char *_cur = errors_buf;
	for (int i = 0; i < failures->size; ++i) {
		int _r = snprintf(_cur, remaining, "%zu\n", failures->data[i]);
		_cur += _r;
		remaining -= _r;
		// TODO: Check that the substraction can be performed without underflowing.
	}
	printf("List of failed blocks:\n");
	remaining = _cur - errors_buf;
	_cur = errors_buf;
	while (remaining > 0) {
		size_t _r = fwrite(_cur, 1, remaining, stdout);
		if (_r > 0) {
			remaining -= _r;
		} else {
			warn("fwrite failed, errno may be set");
			return;
		}
	}
}

/* Call as `burndisk <read|write> diskname`
 * Outputs periodic status information and a final execution summary to stdout,
 * errors and exceptional conditions to stderr.
 */

int main(int argc, char** argv) {
	/* Trap SIGTERM & SIGINT to exit gracefully */
	struct sigaction sa = {
		.sa_handler = sighandler,
	};
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	char* prog_name = argc >= 1 ? argv[0] : "burndisk";
	if (argc != 3) {
		errx(1, "Usage: %s <read|write> diskname", prog_name);
	}
	int is_read = strcmp(argv[1], "read") == 0;
	int is_write = strcmp(argv[1], "write") == 0;
	if (!is_read && !is_write) {
		errx(1, "Use \"read\" or \"write\" not \"%s\".", argv[1]);
	}
	char* diskname = argv[2];

	/* Open the block device and get its size */
	int disk_fd = open(diskname, O_RDWR | O_DIRECT, 0); // FIXME: O_SYNC necessary to detect write errors?
	if (disk_fd == -1) {
		err(1, "open %s", diskname);
	}
	struct stat sb;
	if (fstat(disk_fd, &sb) == -1) {
		err(1, "fstat");
	}
	if ((sb.st_mode & S_IFMT) != S_IFBLK) {
		warnx("File %s is not a block device.", diskname);
	}
	size_t num_blocks = get_disk_4k_blocks(disk_fd);

	/* Allocate and initialize a buffer to hold our random pattern */
	char* buf = mmap(NULL, RANDBUFSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
	if (buf == NULL) {
		err(1, "mmap");
	}
	int* p = (int*)buf;
	srandom(RAND_SEED_BUF_INIT);
	// Stride length deliberately yields a 0xDEADBEEF_00000000 pattern for easy hexdump recognition
	for (int i = 0; i < RANDBUFSIZE / sizeof(int); i += 2) {
		p[i] = random();
	}

	/* Detect stdout fd type (reg file|pipe) to control whether to seek() or terminal-erase progress lines */
	struct stat stdout_sb;
	if (fstat(STDOUT_FILENO, &stdout_sb) == -1) {
		err(1, "fstat stdout");
	}
	bool stdout_is_terminal = (stdout_sb.st_mode & S_IFMT) == S_IFCHR;
	bool stdout_is_file = (stdout_sb.st_mode & S_IFMT) == S_IFREG;
	if (stdout_is_file) {
		setvbuf(stdout, NULL, _IONBF, 0);
	}

	/* Walk the disk */
	size_t blk;
	blk_arr_t failures = blk_array_init();
	off_t pos = 0;
	srandom(RAND_SEED_DISK_WALK);
	// Buffer used for I/O to the disk
	char* io_buf = mmap(NULL, BLKSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
	// Our tag is always in the middle of the block
	size_t* tag = (size_t*)&io_buf[BLKSIZE / 2];
	// Check that *tag is suitably aligned
	assert(!((uintptr_t)tag & ~-sizeof(size_t)));
	if (is_write) {
		char* write_buf = io_buf;
		for (blk = 0; blk < num_blocks && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++blk) {
			long window_offset = random() % BLKSIZE;
			char* window = &buf[window_offset];
			memcpy(write_buf, window, BLKSIZE);
			/* Tag the pattern in the middle of the block with its block number */
			*tag = blk;
			if (pwrite(disk_fd, io_buf, BLKSIZE, pos) == -1) {
				push_blk(&failures, blk);
			}
			// Report status each 256MiB
			if (blk % (1024 * 64) == 0) {
				if (stdout_is_file) {
					lseek(STDOUT_FILENO, 0, SEEK_SET);
					ftruncate(STDOUT_FILENO, 0);
				}
				if (stdout_is_terminal) {
					// TODO: erase previous line
				}
				printf("Block %zu, %zuMiB written, %zu failures\n", blk, blk / 256, failures.size);
				fflush(stdout);
			}
			pos += BLKSIZE;
		}
		printf("Disk write completed. %zu blocks, %luMiB verified, %zu failures\n", blk, blk / 256, failures.size);
		if (failures.size > 0)
			print_failures(&failures);
	}
	else {
		char* read_buf = io_buf;
		for (blk = 0; blk < num_blocks && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++blk) {
			long window_offset = random() % BLKSIZE;
			char* window = &buf[window_offset];
			ssize_t res;
			if ((res = pread(disk_fd, io_buf, BLKSIZE, pos)) != BLKSIZE) {
				push_blk(&failures, blk);
				/* TODO: Record this is an I/O failure, not a data verification failure */
			}
			/* Save the random pattern in the middle of the window,
			   overwrite it with the tag we're expecting. */
			char* mid_window = window + BLKSIZE/2;
			size_t saved_tag;
			memcpy(&saved_tag, mid_window, sizeof(saved_tag));
			memcpy(mid_window, &blk, sizeof(saved_tag));
			/* Verify the block */
			if (memcmp(window, io_buf, BLKSIZE) != 0) {
				push_blk(&failures, blk);
			}
			/* Restore the random pattern in the middle of the window */
			memcpy(mid_window, &saved_tag, sizeof(saved_tag));
			// Report status each 256MiB
			if (blk % (1024 * 64) == 0) {
				if (stdout_is_file) {
					lseek(STDOUT_FILENO, 0, SEEK_SET);
					ftruncate(STDOUT_FILENO, 0);
				}
				if (stdout_is_terminal) {
					// TODO: erase previous line
				}
				printf("Block %zu, %zuMiB verified, %zu failures\n", blk, blk / 256, failures.size);
			}
			pos += BLKSIZE;
		}
		printf("Disk verification completed. %zu blocks, %zuMiB verified, %zu failures\n", blk, blk / 256, failures.size);
		if (failures.size > 0)
			print_failures(&failures);
	}
}
