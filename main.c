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

#include "blkvec.h"
#include "hash.h"
#include "randwalk.h"
#include "timespec.h"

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

/* Call as `burndisk <read|write> [sequential] <diskname>`
 * or      `burndisk <read|write> [random] <diskname>
 * zone_size is fixed at 1GiB but may be changed in the future
 * Outputs periodic status information and a final execution summary to stdout,
 * errors and exceptional conditions to stderr.
 */

#define REPORT_STATUS(format, ...) \
do { \
	if (stdout_is_file) { \
		lseek(STDOUT_FILENO, 0, SEEK_SET); \
		ftruncate(STDOUT_FILENO, 0); \
	} \
	if (stdout_is_terminal) { \
		; \
	} \
	printf(format, ##__VA_ARGS__); \
} while (0)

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
	char* randbuf = mmap(NULL, RANDBUFSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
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
	if (is_sequential) {
		if (is_write) {
			for (blk = 0; blk < num_blocks && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++blk) {
				long window_offset = random() % BLKSIZE;
				char* window = &randbuf[window_offset];
				memcpy(io_buf, window, BLKSIZE);
				/* Tag the pattern in the middle of the block with its block number */
				*tag = blk;
				if (pwrite(disk_fd, io_buf, BLKSIZE, pos) == -1) {
					push_blk(&failures, blk);
				}
				// Report status each 256MiB
				if (blk % (1024 * 64) == 0)
					REPORT_STATUS("Block %zu, %zuMiB written, %zu failures\n", blk, blk/256, failures.size);
				pos += BLKSIZE;
			}
			printf("Disk write completed. %zu blocks, %luMiB verified, %zu failures\n", blk, blk / 256, failures.size);
			if (failures.size > 0)
				print_failures(&failures);
		}
		else {
			for (blk = 0; blk < num_blocks && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++blk) {
				long window_offset = random() % BLKSIZE;
				char* window = &randbuf[window_offset];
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
				if (blk % (1024 * 64) == 0)
					REPORT_STATUS("Block %zu, %zuMiB verified, %zu failures\n", blk, blk / 256, failures.size);
				pos += BLKSIZE;
			}
			printf("Disk verification completed. %zu blocks, %zuMiB verified, %zu failures\n", blk, blk / 256, failures.size);
			if (failures.size > 0)
				print_failures(&failures);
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
		const int    disk_bit_offset = 18;  // There are 256 * 1024 * 4KiB blocks in 1GiB
		const size_t disk_zone_size  = BLKSIZE * (1<<disk_bit_offset); // 1GiB
		const int    zone_size_range = disk_bit_offset + 1;
		size_t zone_cnt = num_blocks / (1<<disk_bit_offset);
		size_t last_zone_remainder = num_blocks % (1<<disk_bit_offset);
		size_t zone;
		size_t blk_cnt = 0;
		for (zone = 0; zone < zone_cnt && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++zone) {
			unsigned zone_bit_offset   = random() % zone_size_range;
			size_t   subzone_size      = BLKSIZE << zone_bit_offset;
			size_t   subzone_blk_cnt   = 1<<(disk_bit_offset - zone_bit_offset);
			printf("############ Zone %zu bit offset is %u, there are %zu subzones each %zu bytes big\n", zone, zone_bit_offset, subzone_blk_cnt, subzone_size);
			size_t   subzone_idx, subzone;
			randwalk_state_t state;
			init_randwalk_state(&state, zone_size_range - zone_bit_offset);
			for (subzone_idx = 0; subzone_idx < subzone_blk_cnt && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++subzone_idx) {
				bool first_in_subzone=true;
				subzone = feistel(&state, subzone_idx);
				size_t blk_idx;
				for (blk_idx = 0; blk_idx < subzone_size/BLKSIZE && !atomic_load_explicit(&terminate_requested, memory_order_relaxed); ++blk_idx) {
					blk = zone*(1<<disk_bit_offset) + subzone*(1<<zone_bit_offset) + blk_idx;  // TODO move this outside the loop
					pos = blk * BLKSIZE;
					size_t window_offset = ejb_hash(&blk, sizeof(blk)) % (RANDBUFSIZE - BLKSIZE);
					char* randbuf_window = &randbuf[window_offset];
					if (is_write) {
						memcpy(io_buf, randbuf_window, BLKSIZE);
						/* Tag the pattern in the middle of the block with its block number */
						*tag = blk;
						if (first_in_subzone)
							printf("Writing blk %zu at pos %lu\n", blk, pos);
						first_in_subzone=false;
						if (pwrite(disk_fd, io_buf, BLKSIZE, pos) == -1) {
							push_blk(&failures, blk);
						}
					} else /* is_read */ {
						if (pread(disk_fd, io_buf, BLKSIZE, pos) != BLKSIZE) {
							push_blk(&failures, blk);
						}
						/* Save the random pattern in the middle of the window, overwrite it with the tag we're expecting. */
						char* mid_window = &randbuf_window[BLKSIZE/2];
						size_t saved_tag;
						memcpy(&saved_tag, mid_window, sizeof(saved_tag));
						memcpy(mid_window, &blk, sizeof(saved_tag));
						/* Verify the block */
						if (memcmp(randbuf_window, io_buf, BLKSIZE) != 0) {
							push_blk(&failures, blk);
						}
						/* Restore the random pattern in the middle of the window */
						memcpy(mid_window, &saved_tag, sizeof(saved_tag));
					}
					blk_cnt += 1;
					// Report status each 256MiB
					if (blk_cnt % (1024 * 64) == 0) {
						const double MiB_processed = 256;
						struct timespec ts_now;
						clock_gettime(CLOCK_REALTIME, &ts_now);
						double elapsed = tstod(timespec_sub(ts_now, ts_last));
						ts_last = ts_now;
						if (is_write)
							REPORT_STATUS("%zu blocks, %zuMiB written, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, MiB_processed/elapsed, failures.size);
						else /* is_read */
							REPORT_STATUS("%zu blocks, %zuMiB read, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, MiB_processed/elapsed, failures.size);
					}
				}
			}
		}
		printf("Random walk finished, now %zu blocks remaining in the last zone.\n", last_zone_remainder);
		size_t blk_start = zone_cnt*(1<<disk_bit_offset);
		for (size_t blk_idx = 0; blk_idx < last_zone_remainder; ++blk_idx) {
			blk = blk_start + blk_idx;
			pos = blk * BLKSIZE;
			size_t window_offset = ejb_hash(&blk, sizeof(blk)) % (RANDBUFSIZE - BLKSIZE);
			char* randbuf_window = &randbuf[window_offset];
			if (is_write) {
				memcpy(io_buf, randbuf_window, BLKSIZE);
				/* Tag the pattern in the middle of the block with its block number */
				*tag = blk;
				// if (first_in_subzone)
				// 	warnx("Writing blk %zu at pos %lu", blk, pos);
				// first_in_subzone=false;
				if (pwrite(disk_fd, io_buf, BLKSIZE, pos) == -1) {
					push_blk(&failures, blk);
				}
			} else /* is_read */ {
				if (pread(disk_fd, io_buf, BLKSIZE, pos) != BLKSIZE) {
					push_blk(&failures, blk);
				}
				/* Save the random pattern in the middle of the window, overwrite it with the tag we're expecting. */
				char* mid_window = &randbuf_window[BLKSIZE/2];
				size_t saved_tag;
				memcpy(&saved_tag, mid_window, sizeof(saved_tag));
				memcpy(mid_window, &blk, sizeof(saved_tag));
				/* Verify the block */
				if (memcmp(randbuf_window, io_buf, BLKSIZE) != 0) {
					push_blk(&failures, blk);
				}
				/* Restore the random pattern in the middle of the window */
				memcpy(mid_window, &saved_tag, sizeof(saved_tag));
			}
			blk_cnt += 1;
			// Report status each 256MiB
			if (blk_cnt % (1024 * 64) == 0) {
				const double MiB_processed = 256;
				struct timespec ts_now;
				clock_gettime(CLOCK_REALTIME, &ts_now);
				double elapsed = tstod(timespec_sub(ts_now, ts_last));
				ts_last = ts_now;
				if (is_write)
					REPORT_STATUS("Final zone, %zu blocks, %zuMiB written, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, MiB_processed/elapsed, failures.size);
				else /* is_read */
					REPORT_STATUS("Final zone, %zu blocks, %zuMiB read, %f MiB/s, %zu failures\n", blk_cnt, blk_cnt/256, MiB_processed/elapsed, failures.size);
			}
		}
		printf("Disk verification completed. %zu blocks, %zuMiB verified, %zu failures\n", blk, blk / 256, failures.size);
		if (failures.size > 0)
			print_failures(&failures);
	}
}
