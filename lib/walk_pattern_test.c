#include "walk_patterns.h"
#include <err.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Usage: walk_pattern_test <sequential> <blk_cnt>
 *        walk_pattern_test <random> <blk_cnt> <zone_blk_cnt_exp>
 *        walk_pattern_test <range> <range_spec>
 */
int main(int argc, char *argv[]) {
	if (argc < 2)
		errx(1, "Bad usage.");
	bool is_sequential = strcmp(argv[1], "sequential") == 0;
	bool is_random = strcmp(argv[1], "random") == 0;
	bool is_range = strcmp(argv[1], "range") == 0;
	if (!is_sequential && !is_random && !is_range) {
		errx(1, "First argument must be \"sequential\", \"random\", or \"range\" not \"%s\".", argv[1]);
	}
	size_t blk_cnt;
	unsigned zone_blk_cnt_exp;
	char *range_spec;
	if (is_sequential) {
		if (argc != 3)
			errx(1, "Bad usage.");
		blk_cnt = strtol(argv[2], NULL, 10);
	}
	if (is_random) {
		if (argc != 4)
			errx(1, "Bad usage.");
		blk_cnt = strtol(argv[2], NULL, 10);
		zone_blk_cnt_exp = strtol(argv[3], NULL, 10);
	}
	if (is_range) {
		if (argc != 3)
			errx(1, "Bad usage.");
		range_spec = argv[2];
	}
	/* """Walk""" the disk */
	size_t blk = 0;
	if (is_sequential) {
		seq_state_t s = seq_state_init(blk_cnt);
		while (seq_disk_walk(&blk, &s)) {
			printf("%zu\n", blk);
		}
	}
	else if (is_random) {
		rand_state_t s = rand_state_init(blk_cnt, zone_blk_cnt_exp);
		size_t previous_subzone_blk_cnt_exp = 0;
		bool zone_changed = false;
		while (rand_disk_walk(&blk, &zone_changed, &previous_subzone_blk_cnt_exp, &s)) {
			printf("%zu\n", blk);
			if (zone_changed) {
				zone_changed = false;
				printf("New zone. Old zone's blk cnt exp: %zu\n", previous_subzone_blk_cnt_exp);
			}
		}
	}
	else if (is_range) {
		range_state_t s = range_state_init(range_spec);
		while (range_disk_walk(&blk, &s)) {
			printf("%zu\n", blk);
		}
	}
	else
		errx(1, "Unreachable.");
}