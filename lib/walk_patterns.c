#include "walk_patterns.h"

#include <assert.h>
#include <err.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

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

bool range_disk_walk(size_t *retval, range_state_t *s) {
	if (s->curr_range == s->range_cnt)
		return false;
	*retval = s->base[s->curr_range] + s->curr_length;
	s->curr_length += 1;
	if (s->curr_length == s->length[s->curr_range]) {
		s->curr_length = 0;
		s->curr_range += 1;
	}
	return true;
}

range_state_t range_state_init(char *range_spec) {
	/* We will iterate through the amount of ranges in `range_spec` twice.
	 * Once so we know how many ranges there are, and can thus preallocate enough memory,
	 * Once to do the actual parsing
	 */
	char *range_spec_cpy = strdup(range_spec);

	size_t amt = 0;
	if (strtok(range_spec, ",")) {
		amt += 1;
		while (strtok(NULL, ",")) {
			amt += 1;
		}
	}
	else {
		warnx("%s: unable to parse %s", __func__, range_spec_cpy);
		warnx("%s: returning empty range iterator.", __func__);
	}
	size_t *base_arr = calloc(amt, sizeof(size_t));
	size_t *lengths_arr = calloc(amt, sizeof(size_t));
	char *comma_state = NULL;
	char *hypen_state = NULL;
	char *tok = strtok_r(range_spec_cpy, ",", &comma_state);
	for (size_t i = 0; tok; tok=strtok_r(NULL, ",", &comma_state), ++i) {
		/* strtol copes with non-digit bytes gracefully, but the only way to check for failure
		 * is to clear errno before calling it*/
		char *endptr = tok;
		size_t base = strtol(tok, &endptr, 10);
		if (tok == endptr)
			errx(1, "%s: failed to parse \"%s\" as a number", __func__, tok);
		char *hypen = strtok_r(tok, "-", &hypen_state);
		/* Remember that ranges are of the format "3-7", which means "start at 3 and count up to 7, inclusive"
		 * This means that to calculate `length` we need to subtract the base from the length (and add 1 for the inclusive)
		 */
		size_t length;
		if ((hypen = strtok_r(NULL, "-", &hypen_state))) {
			char *endptr = hypen;
			length = strtol(hypen, &endptr, 10);
			if (hypen == endptr)
				errx(1, "%s: failed to parse \"%s\" as a number", __func__, hypen);
			assert(length >= base);
			length = length - base + 1;
		}
		else /* !hypen */ {
			length = 1;
		}
		base_arr[i] = base;
		lengths_arr[i] = length;
	}
	range_state_t retval = {
		.curr_range = 0,
		.curr_length = 0,
		.range_cnt = amt,
		.base = base_arr,
		.length = lengths_arr,
	};
	free(range_spec_cpy);
	return retval;
}