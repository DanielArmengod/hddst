#include "walk_patterns.h"

#include <stdio.h>

seq_state_t seq_state_init(size_t blk_cnt) {
	seq_state_t retval = {
		.blk = 0,
		.blk_cnt = blk_cnt
	};
	return retval;
}

bool seq_disk_walk(size_t *retval, seq_state_t *s) {
	if (s->blk < s->blk_cnt) {
		*retval = s->blk;
		s->blk += 1;
		return true;
	}
	return false;
}

rand_state_t rand_state_init(size_t blk_cnt, unsigned zone_blk_cnt_exp) {
	randwalk_state_t rwst;
	// unsigned subzone_blk_cnt_exp_range = ;
	unsigned subzone_zero__blk_cnt_exp = random() % (zone_blk_cnt_exp + 1);
	unsigned zone_zero__subzone_cnt_exp = zone_blk_cnt_exp - subzone_zero__blk_cnt_exp;
	init_randwalk_state(&rwst, zone_zero__subzone_cnt_exp);
	size_t zone_cnt = blk_cnt >> zone_blk_cnt_exp;
	size_t subzone_zero__blk_cnt = 1<<subzone_zero__blk_cnt_exp;
	rand_state_t retval = {
		.blk = 0,
		.blk_cnt = blk_cnt,

		.zone = 0,
		.zone_cnt = zone_cnt,
		.zone_blk_cnt_exp = zone_blk_cnt_exp,

		.subzone = 0,
		.subzone_blk_cnt_exp = subzone_zero__blk_cnt_exp,
		.subzone_image = feistel(&rwst, 0),
		.subzone_cnt = 1<<zone_zero__subzone_cnt_exp,

		.subzone_blk = 0,
		.subzone_blk_cnt = subzone_zero__blk_cnt,

		.feistel_state = rwst
	};
	return retval;
}

bool rand_disk_walk(size_t *retval, bool *zone_changed, size_t *previous_subzone_blk_cnt_exp, rand_state_t *s) {
	/* Three nested iterations:
	 * At the top level iterate (randomly or sequentially, doesn't matter much) over all zones
	 * For each zone iterate randomly over all its sub-zones
	 * For each subzone iterate sequentially over all its blocks
	 *
	 * Each block has its own LBA that can be calculated. We hash this LBA to get a random offset into our buffer of
	 * random data.
	 * */
	if (getenv("RANDSEED")) {
		srandom(strtol(getenv("RANDSEED"), NULL, 10));
	}
	if (s->blk == s->blk_cnt)
		return false;
	if (s->zone == s->zone_cnt) {
		*retval = s->blk;
		s->blk += 1;
		return true;
	}
	*retval = (s->zone<<s->zone_blk_cnt_exp) + (s->subzone_image<<s->subzone_blk_cnt_exp) + s->subzone_blk;
	s->blk += 1;
	s->subzone_blk += 1;
	if (s->subzone_blk == s->subzone_blk_cnt) {
		/* We've exhausted this subzone */
		// fprintf(stderr, "############## Subzone %zu\n", s->subzone_image);
		s->subzone_blk = 0;
		s->subzone += 1;
		if (s->subzone == s->subzone_cnt) {
			/* We've exhausted this zone */
			*zone_changed = true;
			// fprintf(stderr, "############## Zone of 2^%u blks-per-zone\n", s->zone_blk_cnt_exp);
			s->zone += 1;
			s->subzone = 0;
			/* To open up a new zone we need to come up with the "blocks-per-subzone" value */
			/* This will yield the "subzones-in-zone" count which is "blocks-in-zone"/"blocks_in_subzone" */
			s->subzone_blk_cnt_exp = random() % (s->zone_blk_cnt_exp + 1);
			*previous_subzone_blk_cnt_exp = s->subzone_blk_cnt_exp;
			unsigned subzone_cnt_exp = s->zone_blk_cnt_exp - s->subzone_blk_cnt_exp;
			s->subzone_cnt = 1<<subzone_cnt_exp;
			init_randwalk_state(&s->feistel_state, subzone_cnt_exp);
			s->subzone_image = feistel(&s->feistel_state, s->subzone);
			s->subzone_blk_cnt = 1<<s->subzone_blk_cnt_exp;
		}
		else {
			s->subzone_image = feistel(&s->feistel_state, s->subzone);
		}
	}
	return true;
}