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

#include "blkvec.h"
#include "hash.h"
#include "randwalk.h"
#include "timespec.h"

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
	uint64_t exp_as_u64 = (uint64_t) subzone_blk_cnt_exponent; \
	write(5, &elapsed, sizeof(elapsed)); \
	write(5, &exp_as_u64, sizeof(uint64_t)); \
} while (0)

typedef struct
{
	const void *randbuf;
	void *io_buf;
	blk_arr_t *failures;
	size_t *failure_cnt;
	long salt;
	int disk_fd;
	bool is_write;
}	process_block_params_t;

void process_block(size_t blk, process_block_params_t *params) {
	const void *randbuf = params->randbuf;
	void *io_buf = params->io_buf;
	blk_arr_t *failures = params->failures;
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
			push_blk(failures, blk);
			*failure_cnt+=1;
		}
	}

	else /* is_read */ {
		if (pread(disk_fd, io_buf, BLKSIZE, pos) != BLKSIZE) {
			push_blk(failures, blk);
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
			push_blk(failures, blk);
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

/* Call as `burndisk <read|write> [sequential] <diskname>`
 * or      `burndisk <read|write> [random] <diskname>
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
	char* prog_name = argc >= 1 ? argv[0] : "burndisk";
	if (argc != 4) {
		errx(1, "Usage: %s <read|write> <sequential|random> diskname", prog_name);
	}
	bool is_read = strcmp(argv[1], "read") == 0;
	bool is_write = strcmp(argv[1], "write") == 0;
	if (!is_read && !is_write) {
		errx(1, "First argument must be \"read\" or \"write\" not \"%s\".", argv[1]);
	}
	bool is_sequential = strcmp(argv[2], "sequential") == 0;
	bool is_random = strcmp(argv[2], "random") == 0;
	if (!is_sequential && !is_random) {
		errx(1, "Second argument must be \"sequential\" or \"random\" not \"%s\".", argv[1]);
	}
	char* diskname = argv[3];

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
	size_t blk, failure_cnt = 0;
	blk_arr_t failures = blk_array_init();
	srandom(RAND_SEED_DISK_WALK);
	// Buffer used for I/O to the disk
	void* io_buf = mmap(NULL, BLKSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
	process_block_params_t params = {
		.disk_fd = disk_fd,
		.is_write = is_write,
		.randbuf = randbuf,
		.io_buf = io_buf,
		.failure_cnt = &failure_cnt,
		.failures = &failures
	};

	if (is_sequential) {
		for (blk = 0; blk < num_blocks && !TERMINATE(); ++blk) {
			process_block(blk, &params);
			// Report status each 256MiB
			if (blk % (1024 * 64) == 1024 * 64 - 1) {
				if (is_write)
					REPORT_STATUS("Block %zu, %zuMiB written, %f MiB/s, %zu failures\n", blk, blk/256, speed, failure_cnt);
				else
					REPORT_STATUS("Block %zu, %zuMiB verified, %f MiB/s, %zu failures\n", blk, blk / 256, speed, failure_cnt);
			}
		}
	}
	else /* is_random */ {
		/* Three nested iterations:
		 * At the top level iterate (randomly or sequentially, doesn't matter much) over all zones
		 * For each zone iterate randomly over all its sub-zones
		 * For each subzone iterate sequentially over all its blocks
		 *
		 * Each block has its own LBA that can be calculated. We hash this LBA to get a random offset into our buffer of
		 * random data.
		 * */
		const int    zone_blk_cnt_exponent = 18;  // There are 256 * 1024 * 4KiB blocks in 1GiB
		const size_t disk_zone_size  = BLKSIZE * (1<<zone_blk_cnt_exponent); // 1GiB
		const int    zone_size_range = zone_blk_cnt_exponent + 1;
		size_t zone_cnt = num_blocks / (1<<zone_blk_cnt_exponent);
		size_t last_zone_remainder = num_blocks % (1<<zone_blk_cnt_exponent);
		size_t zone;
		size_t blk_cnt = 0;
		struct timespec ts_zone_last = ts_last;
		for (zone = 0; zone < zone_cnt && !TERMINATE(); ++zone) {
			unsigned subzone_blk_cnt_exponent = random() % zone_size_range;
			size_t   subzone_size	            = BLKSIZE << subzone_blk_cnt_exponent;
			size_t   subzone_cnt              = 1<<(zone_blk_cnt_exponent - subzone_blk_cnt_exponent);
			size_t   subzone_idx, subzone;
			printf("############ Zone %zu size exponent is %u, there are %zu subzones each %zu bytes big\n",
				zone, subzone_blk_cnt_exponent, subzone_cnt, subzone_size);
			randwalk_state_t state;
			init_randwalk_state(&state, zone_blk_cnt_exponent - subzone_blk_cnt_exponent);
			for (subzone_idx = 0; subzone_idx < subzone_cnt && !TERMINATE(); ++subzone_idx) {
				subzone = feistel(&state, subzone_idx);
				size_t blk_idx;
				for (blk_idx = 0; blk_idx < subzone_size/BLKSIZE && !TERMINATE(); ++blk_idx) {
					blk = zone*(1<<zone_blk_cnt_exponent) + subzone*(1<<subzone_blk_cnt_exponent) + blk_idx;  // TODO move this outside the loop
					process_block(blk, &params);
					blk_cnt += 1;
					// Report status each 256MiB
					if (blk_cnt % (1024 * 64) == 1024 * 64 - 1) {
						if (is_write)
							REPORT_STATUS("%zu blocks, %zuMiB written, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, speed, failure_cnt);
						else /* is_read */
							REPORT_STATUS("%zu blocks, %zuMiB read, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, speed, failure_cnt);
					}
				}
			}
			REPORT_STATUS_RANDWALK();
		}
		printf("Random walk finished, now %zu blocks remaining in the last zone.\n", last_zone_remainder);
		size_t blk_start = zone_cnt*(1<<zone_blk_cnt_exponent);
		for (size_t blk_idx = 0; blk_idx < last_zone_remainder && !TERMINATE(); ++blk_idx) {
			blk = blk_start + blk_idx;
			process_block(blk, &params);
			blk_cnt += 1;
			// Report status each 256MiB
			if (blk_cnt % (1024 * 64) == 1024 * 64 - 1) {
				if (is_write)
					REPORT_STATUS("Final zone, %zu blocks, %zuMiB written, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, speed, failure_cnt);
				else /* is_read */
					REPORT_STATUS("Final zone, %zu blocks, %zuMiB read, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, speed, failure_cnt);
			}
		}
	}

	printf("Disk verification completed. %zu blocks, %zuMiB verified, %zu failures\n", blk, blk / 256, failure_cnt);
	if (failures.size > 0) {
		printf("Printing first MAX_BAD_BLOCKS failures\n");
		print_failures(&failures);
	}
}