#ifndef HDDST_WALK_PATTERNS_H
#define HDDST_WALK_PATTERNS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "randwalk.h"

typedef struct {
	size_t blk;
	size_t blk_cnt;
} seq_state_t;

typedef struct {
	size_t blk;
	size_t blk_cnt;

	size_t zone;
	size_t zone_cnt;
	unsigned zone_blk_cnt_exp;

	size_t subzone;
	unsigned subzone_blk_cnt_exp;
	size_t subzone_cnt;
	size_t subzone_image;

	size_t subzone_blk;
	size_t subzone_blk_cnt;

	randwalk_state_t feistel_state;
} rand_state_t;

typedef struct {
	size_t curr_range;
	size_t curr_length;
	size_t range_cnt;
	size_t *base;
	size_t *length;
} range_state_t;

seq_state_t seq_state_init(size_t blk_cnt);
bool seq_disk_walk(size_t *retval, seq_state_t *state);
rand_state_t rand_state_init(size_t blk_cnt, unsigned zone_blk_cnt_exp);
bool rand_disk_walk(size_t *retval, bool *zone_changed, size_t *previous_subzone_blk_cnt_exp, rand_state_t *state);
range_state_t range_state_init(char *range_spec);
bool range_disk_walk(size_t *retval, range_state_t *state);

#endif //HDDST_WALK_PATTERNS_H
