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
#include <time.h>
#include <aio.h>
#include <errno.h>

#include "blkvec.h"
#include "hash.h"
#include "timespec.h"
#include "walk_patterns.h"

#define BLKSIZE 4096
#define RANDBUFSIZE (BLKSIZE * 40)
#define RAND_SEED_BUF_INIT 42
#define RAND_SEED_DISK_WALK 69420

#define TERMINATE() atomic_load_explicit(&terminate_requested, memory_order_relaxed)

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

#define REPORT_STATUS(format, ...) \
do { \
	double elapsed; \
  double speed = calculate_speed(&ts_last, &elapsed); \
	if (stdout_is_file) { \
		lseek(STDOUT_FILENO, 0, SEEK_SET); \
		ftruncate(STDOUT_FILENO, 0); \
	} \
	if (stdout_is_terminal) { \
		; \
	} \
	printf(format, ##__VA_ARGS__); \
	write(4, &elapsed, sizeof(elapsed)); \
} while (0)

#define REPORT_STATUS_RANDWALK() \
do { \
	double elapsed; \
	(void) calculate_speed(&ts_zone_last, &elapsed); \
	uint64_t exp_as_u64 = (uint64_t) previous_subzone_blk_cnt_exp; \
	write(5, &elapsed, sizeof(elapsed)); \
	write(5, &exp_as_u64, sizeof(uint64_t)); \
} while (0)

typedef struct
{
	const void *randbuf;
	void *io_buf;
	blk_arr_t *io_failures;
	blk_arr_t *io_errnos;
	blk_arr_t *verification_failures;
	size_t *failure_cnt;
	long salt;
	int disk_fd;
	bool is_write;
}	process_block_params_t;

void process_block(size_t blk, process_block_params_t *params) {
	const void *randbuf = params->randbuf;
	void *io_buf = params->io_buf;
	blk_arr_t *io_failures = params->io_failures;
	blk_arr_t *io_errnos = params->io_errnos;
	blk_arr_t *verification_failures = params->verification_failures;
	size_t *failure_cnt = params->failure_cnt;
	long salt = params->salt;  // TODO incorporate this in the ejb_hash function
	int disk_fd = params->disk_fd;
	bool is_write = params->is_write;

	size_t pos = blk * BLKSIZE;
	size_t window_offset = ejb_hash(&blk, sizeof(blk)) % (RANDBUFSIZE - BLKSIZE);
	const void* randbuf_window = randbuf + window_offset;
	size_t* tag = io_buf + (BLKSIZE / 2);

	if (is_write) {
		memcpy(io_buf, randbuf_window, BLKSIZE);
		/* Tag the pattern in the middle of the block with its block number */
		*tag = blk;
		if (pwrite(disk_fd, io_buf, BLKSIZE, pos) == -1) {
			int saved_errno = errno;
			push_blk(io_failures, blk);
			push_blk(io_errnos, (size_t) saved_errno);
			*failure_cnt+=1;
		}
	}

	else /* is_read */ {
		if (pread(disk_fd, io_buf, BLKSIZE, pos) != BLKSIZE) {
			int saved_errno = errno;
			push_blk(io_failures, blk);
			push_blk(io_errnos, (size_t) saved_errno);
			*failure_cnt+=1;
			goto end_read;
		}
		/* Save the random pattern in the middle of the window, overwrite it with the tag we're expecting. */
		void* mid_window = (void*) randbuf_window + BLKSIZE/2;
		size_t saved_tag;
		memcpy(&saved_tag, mid_window, sizeof(saved_tag));
		memcpy(mid_window, &blk, sizeof(saved_tag));
		/* Verify the block */
		if (memcmp(randbuf_window, io_buf, BLKSIZE) != 0) {
			push_blk(verification_failures, blk);
			*failure_cnt+=1;
		}
		/* Restore the random pattern in the middle of the window */
		memcpy(mid_window, &saved_tag, sizeof(saved_tag));
end_read:
		;
	}
}

double calculate_speed(struct timespec *ts_last, double *elapsed) {
	const double MiB_processed = 256;
	struct timespec ts_now;
	clock_gettime(CLOCK_REALTIME, &ts_now);
	*elapsed = tstod(timespec_sub(ts_now, *ts_last));
	*ts_last = ts_now;
	return MiB_processed / *elapsed;
}

typedef enum {
	WALK_INVALID,
	WALK_SEQ,
	WALK_RAND,
	WALK_RANGE,
} walk_type_e;

/* Call as `hddst <read|write> sequential <diskname>`
 * or      `hddst <read|write> random <diskname>
 * or      `hddst <read|write> range <range-spec> <diskname>
 * zone_size is fixed at 1GiB but may be changed in the future
 *
 * Outputs periodic status information and a final execution summary to stdout,
 * errors and exceptional conditions to stderr.
 *
 * Sequential pattern expects file descriptor 4 to be open for writing.
 * Random pattern expects file descriptors 4 and 5 to be open for writing.
 * FD 4 contains timestamps (double-precision float) at which 256MiB byte boundaries were written.
 * FD 5 contains timestamps (double-precision float) and exponent (uint64_t) at zone change boundaries.
 */
int main(int argc, char** argv) {
	/* Trap SIGTERM & SIGINT to exit gracefully */
	struct sigaction sa = {
		.sa_handler = sighandler,
	};
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	char* prog_name = argc >= 1 ? argv[0] : "hddst";
	// if (argc != 4) {
	// 	errx(1, "Usage: %s <read|write> <sequential|random> diskname", prog_name);
	// }
	walk_type_e walk_type =	WALK_INVALID;
	bool is_read = strcmp(argv[1], "read") == 0;
	bool is_write = strcmp(argv[1], "write") == 0;
	char *range_spec;
	if (!is_read && !is_write) {
		errx(1, "First argument must be \"read\" or \"write\" not \"%s\".", argv[1]);
	}
	if (strcmp(argv[2], "sequential") == 0)
		walk_type = WALK_SEQ;
	else if (strcmp(argv[2], "random") == 0)
		walk_type = WALK_RAND;
	else if (strcmp(argv[2], "range") == 0) {
		walk_type = WALK_RANGE;
		range_spec = argv[3];
		argv[3] = argv[4]; // shift
	}
	else
		errx(1, "Second argument must be \"sequential\", \"random\" or \"range\" not \"%s\".", argv[1]);
	char *diskname = argv[3];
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
	void* randbuf = mmap(NULL, RANDBUFSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
	if (randbuf == NULL) {
		err(1, "mmap");
	}
	int* p = (int*)randbuf;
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
		/* Disable stdout buffering */
		setvbuf(stdout, NULL, _IONBF, 0);
	}

	/* Walk the disk */
	struct timespec ts_last;
	clock_gettime(CLOCK_REALTIME, &ts_last);
	size_t blk = 0;
	size_t failure_cnt = 0;
	size_t processed_blk_cnt = 0;
	blk_arr_t io_failures = blk_array_init();
	blk_arr_t verification_failures = blk_array_init();
	blk_arr_t io_errnos = blk_array_init();
	srandom(RAND_SEED_DISK_WALK);
	// Buffer used for I/O to the disk
	void* io_buf = mmap(NULL, BLKSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
	process_block_params_t params = {
		.disk_fd = disk_fd,
		.is_write = is_write,
		.randbuf = randbuf,
		.io_buf = io_buf,
		.failure_cnt = &failure_cnt,
		.io_failures = &io_failures,
		.io_errnos = &io_errnos,
		.verification_failures = &verification_failures
	};

	if (walk_type == WALK_SEQ) {
		seq_state_t state = seq_state_init(num_blocks);
		while (seq_disk_walk(&blk, &state) && !TERMINATE()) {
			process_block(blk, &params);
			// Report status each 256MiB
			if (processed_blk_cnt % (1024 * 64) == 1024 * 64 - 1) {
				if (is_write)
					REPORT_STATUS("Block %zu, %zuMiB written, %f MiB/s, %zu failures\n", blk, blk/256, speed, failure_cnt);
				else
					REPORT_STATUS("Block %zu, %zuMiB verified, %f MiB/s, %zu failures\n", blk, blk / 256, speed, failure_cnt);
			}
			processed_blk_cnt += 1;
		}
	}
	else if (walk_type == WALK_RAND) {
		const unsigned FOUR_K_BLOCKS_IN_1_GiB_EXPONENT = 30-12;
		rand_state_t state = rand_state_init(num_blocks, FOUR_K_BLOCKS_IN_1_GiB_EXPONENT);
		struct timespec ts_zone_last = ts_last;
		size_t previous_subzone_blk_cnt_exp;
		bool zone_changed = false;
		while (rand_disk_walk(&blk, &zone_changed, &previous_subzone_blk_cnt_exp, &state) && !TERMINATE()) {
			process_block(blk, &params);
			// Report status each 256MiB
			if (processed_blk_cnt % (1024 * 64) == 1024 * 64 - 1) {
				if (is_write)
					REPORT_STATUS("%zu blocks, %zuMiB written, %f MiB/s, %zu failures\n", processed_blk_cnt, processed_blk_cnt/256, speed, failure_cnt);
				else /* is_read */
					REPORT_STATUS("%zu blocks, %zuMiB read, %f MiB/s, %zu failures\n", processed_blk_cnt, processed_blk_cnt/256, speed, failure_cnt);
			}
			// Report zone changes
			if (zone_changed) {
				zone_changed = false;
				REPORT_STATUS_RANDWALK();
			}
			processed_blk_cnt += 1;
		}
	}
	else if (walk_type == WALK_RANGE) {
		range_state_t state = range_state_init(range_spec);
		while (range_disk_walk(&blk, &state)) {
			process_block(blk, &params);
			processed_blk_cnt += 1;
		}
	}
	switch (walk_type) {
	case WALK_SEQ:
	case WALK_RAND:
		if (is_read)
			printf("Disk verification completed. %zu blocks, %zuMiB verified, %zu failures\n", processed_blk_cnt, processed_blk_cnt / 256, failure_cnt);
		else
			printf("Disk write completed. %zu blocks, %zuMiB written, %zu failures\n", processed_blk_cnt, processed_blk_cnt / 256, failure_cnt);
		break;
	case WALK_RANGE:
		if (is_read)
			printf("Range verification completed. %zu blocks (%zu MiB), %zu failures\n", processed_blk_cnt, processed_blk_cnt / 256, failure_cnt);
		if (is_write)
			printf("Range write complete. %zu blocks (%zu MiB), %zu failures\n", processed_blk_cnt, processed_blk_cnt / 256, failure_cnt);
		break;
	default:
		assert(false); // Unreachable
	}
	if (io_failures.size > 0) {
		printf("Printing first MAX_BAD_BLOCKS I/O failures\n");
		print_failures(&io_failures, NULL);
	}
	if (verification_failures.size > 0) {
		printf("Printing first MAX_BAD_BLOCKS verification failures\n");
		print_failures(&verification_failures, &io_errnos);
	}
}